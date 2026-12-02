#include "android/AppData.h"

#include "platform/AppPaths.h"
#include "platform/Platform.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRandomGenerator>
#include <QTimer>
#include <QXmlStreamReader>

#include <cmath>
#include <cstring>
#include <memory>

namespace AppData {

namespace {

QString tr(const char *text) { return QCoreApplication::translate("AppData", text); }

// adb with `args`; `done` gets the exit code (-1: did not start / timed out), stdout's bytes and stderr's text.
void runAdb(QObject *owner, const QString &adb, const QStringList &args, int timeoutMs,
            const std::function<void(int, const QByteArray &, const QString &)> &done)
{
    auto *p = new QProcess(owner);
    Platform::setCommand(p, adb, args);
    auto finished = std::make_shared<bool>(false);
    auto finish = [p, done, finished](int code) {
        if (std::exchange(*finished, true))
            return;
        const QByteArray out = p->readAllStandardOutput();
        const QString err = Platform::decodeOutput(p->readAllStandardError()).trimmed();
        p->deleteLater();
        done(code, out, err);
    };
    QObject::connect(p, &QProcess::finished, p, [finish](int code, QProcess::ExitStatus status) { finish(status == QProcess::NormalExit ? code : -1); });
    QObject::connect(p, &QProcess::errorOccurred, p, [finish](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            finish(-1);
    });
    QTimer::singleShot(timeoutMs, p, [p, finish] {
        Platform::killTree(p);
        finish(-1);
    });
    p->start();
}

QString runAs(const QString &appId, const QString &command) { return QStringLiteral("run-as %1 %2").arg(shQuote(appId), command); }

// Java's Float.toString / Double.toString style: the shortest text that reads back as the same number.
QString floatText(double v, bool single)
{
    if (std::isnan(v))
        return QStringLiteral("NaN");
    if (std::isinf(v))
        return v > 0 ? QStringLiteral("Infinity") : QStringLiteral("-Infinity");
    for (int precision = 1; precision <= 17; ++precision) {
        const QString s = QString::number(v, 'g', precision);
        const double back = s.toDouble();
        if (single ? float(back) == float(v) : back == v)
            return s.contains(QLatin1Char('.')) || s.contains(QLatin1Char('e')) ? s : s + QStringLiteral(".0");
    }
    return QString::number(v, 'g', 17);
}

// --- protobuf ---

bool readVarint(const QByteArray &b, int &p, quint64 *v)
{
    *v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (p >= b.size())
            return false;
        const uchar c = uchar(b[p++]);
        *v |= quint64(c & 0x7f) << shift;
        if (!(c & 0x80))
            return true;
    }
    return false;
}

void writeVarint(QByteArray &out, quint64 v)
{
    do {
        uchar c = v & 0x7f;
        v >>= 7;
        if (v)
            c |= 0x80;
        out.append(char(c));
    } while (v);
}

void writeTag(QByteArray &out, int field, int wire) { writeVarint(out, quint64(field) << 3 | quint64(wire)); }

void writeBytes(QByteArray &out, int field, const QByteArray &data)
{
    writeTag(out, field, 2);
    writeVarint(out, quint64(data.size()));
    out.append(data);
}

struct Field {
    int number = 0, wire = 0;
    quint64 varint = 0; // wire 0, 1, 5
    QByteArray bytes;   // wire 2
};

// The top-level fields of a message; false when it is not a valid one.
bool fields(const QByteArray &b, QList<Field> *out)
{
    int p = 0;
    while (p < b.size()) {
        quint64 tag;
        if (!readVarint(b, p, &tag) || tag == 0)
            return false;
        Field f;
        f.number = int(tag >> 3);
        f.wire = int(tag & 7);
        switch (f.wire) {
        case 0:
            if (!readVarint(b, p, &f.varint))
                return false;
            break;
        case 1:
            if (p + 8 > b.size())
                return false;
            std::memcpy(&f.varint, b.constData() + p, 8); // little-endian on every platform QODE builds for
            p += 8;
            break;
        case 5: {
            if (p + 4 > b.size())
                return false;
            quint32 v;
            std::memcpy(&v, b.constData() + p, 4);
            f.varint = v;
            p += 4;
            break;
        }
        case 2: {
            quint64 len;
            if (!readVarint(b, p, &len) || len > quint64(b.size() - p))
                return false;
            f.bytes = b.mid(p, int(len));
            p += int(len);
            break;
        }
        default:
            return false;
        }
        out->append(f);
    }
    return true;
}

void dump(const QByteArray &b, int depth, QString &out)
{
    QList<Field> fs;
    if (!fields(b, &fs)) {
        out += QString(depth * 2, QLatin1Char(' ')) + (b.size() == 1 ? tr("(not a protobuf message: 1 byte)") : tr("(not a protobuf message: %1 bytes)").arg(b.size())) + QLatin1Char('\n');
        return;
    }
    const QString indent(depth * 2, QLatin1Char(' '));
    for (const Field &f : std::as_const(fs)) {
        out += indent + QString::number(f.number) + QStringLiteral(": ");
        if (f.wire == 0) {
            out += QString::number(qint64(f.varint)) + QLatin1Char('\n');
        } else if (f.wire == 1) {
            double d;
            std::memcpy(&d, &f.varint, 8);
            out += QStringLiteral("%1 (or %2)\n").arg(QString::number(qint64(f.varint)), floatText(d, false));
        } else if (f.wire == 5) {
            float fl;
            const quint32 v = quint32(f.varint);
            std::memcpy(&fl, &v, 4);
            out += QStringLiteral("%1 (or %2)\n").arg(QString::number(v), floatText(fl, true));
        } else {
            QList<Field> inner;
            const QString text = QString::fromUtf8(f.bytes);
            bool printable = !f.bytes.isEmpty() && !text.contains(QChar::ReplacementCharacter);
            for (const QChar c : text)
                if (c.unicode() < 0x20 && c != QLatin1Char('\n') && c != QLatin1Char('\t'))
                    printable = false;
            if (printable) {
                out += QLatin1Char('"') + text + QStringLiteral("\"\n");
            } else if (depth < 12 && fields(f.bytes, &inner) && !inner.isEmpty()) {
                out += QStringLiteral("{\n");
                dump(f.bytes, depth + 1, out);
                out += indent + QStringLiteral("}\n");
            } else {
                out += QStringLiteral("0x") + QString::fromLatin1(f.bytes.left(64).toHex()) + (f.bytes.size() > 64 ? QStringLiteral("…") : QString())
                       + QLatin1Char('\n');
            }
        }
    }
}

} // namespace

QString shQuote(const QString &text)
{
    QString t = text;
    t.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + t + QLatin1Char('\'');
}

Kind kindOf(const QString &path, const QByteArray &head)
{
    const QString name = path.section(QLatin1Char('/'), -1);
    if (path.startsWith(QLatin1String("shared_prefs/")) && name.endsWith(QLatin1String(".xml")))
        return Kind::SharedPreferences;
    if (name.endsWith(QLatin1String(".preferences_pb")))
        return Kind::PreferencesDataStore;
    if (path.contains(QLatin1String("datastore/")) && name.endsWith(QLatin1String(".pb")))
        return Kind::ProtoDataStore;
    if (name.endsWith(QLatin1String("-wal")) || name.endsWith(QLatin1String("-shm")) || name.endsWith(QLatin1String("-journal"))
        || name.endsWith(QLatin1String(".lck")))
        return Kind::DatabaseSidecar;
    if (head.startsWith("SQLite format 3") || name.endsWith(QLatin1String(".db")) || name.endsWith(QLatin1String(".sqlite"))
        || (path.startsWith(QLatin1String("databases/")) && !name.contains(QLatin1Char('.'))))
        return Kind::Database;
    static const QStringList images{QStringLiteral(".png"), QStringLiteral(".jpg"), QStringLiteral(".jpeg"), QStringLiteral(".webp"), QStringLiteral(".gif"),
                                    QStringLiteral(".bmp")};
    for (const QString &e : images)
        if (name.endsWith(e, Qt::CaseInsensitive))
            return Kind::Image;
    if (!head.isEmpty()) {
        if (head.contains('\0'))
            return Kind::Binary;
        const QString t = QString::fromUtf8(head);
        return t.contains(QChar::ReplacementCharacter) ? Kind::Binary : Kind::Text;
    }
    static const QStringList texts{QStringLiteral(".txt"), QStringLiteral(".json"), QStringLiteral(".xml"), QStringLiteral(".log"), QStringLiteral(".csv"),
                                   QStringLiteral(".properties"), QStringLiteral(".html"), QStringLiteral(".md")};
    for (const QString &e : texts)
        if (name.endsWith(e, Qt::CaseInsensitive))
            return Kind::Text;
    return Kind::Binary;
}

QString explain(const QString &message, const QString &appId)
{
    if (message.contains(QLatin1String("not debuggable")))
        return tr("%1 on the device is a release build: Android lets QODE read an app's data only for a debuggable build. Run the debug "
                  "variant, then open App Data again.")
            .arg(appId);
    if (message.contains(QLatin1String("unknown package")) || message.contains(QLatin1String("is unknown")))
        return tr("%1 is not installed on the device: Run the app first.").arg(appId);
    if (message.contains(QLatin1String("not an application")))
        return tr("%1 is a system package: its data cannot be read.").arg(appId);
    return message;
}

QList<File> parseListing(const QString &output, const QString &appId, QString *error)
{
    QList<File> out;
    for (QString line : output.split(QLatin1Char('\n'))) {
        line = line.trimmed();
        if (line.isEmpty())
            continue;
        if (line.startsWith(QLatin1String("run-as:"))) {
            *error = explain(line, appId);
            return {};
        }
        const int a = line.indexOf(QLatin1Char(' '));
        const int b = line.indexOf(QLatin1Char(' '), a + 1);
        bool okSize = false, okTime = false;
        File f;
        if (a > 0 && b > a) {
            f.size = line.left(a).toLongLong(&okSize);
            f.modified = line.mid(a + 1, b - a - 1).toLongLong(&okTime);
            f.path = line.mid(b + 1);
        }
        if (!okSize || !okTime || f.path.isEmpty())
            continue; // find's / stat's complaints about a file that went away
        if (f.path.startsWith(QLatin1String("./")))
            f.path = f.path.mid(2);
        out << f;
    }
    std::sort(out.begin(), out.end(), [](const File &x, const File &y) { return x.path < y.path; });
    return out;
}

QStringList prefTypes(bool dataStore)
{
    QStringList t{QStringLiteral("string"), QStringLiteral("int"), QStringLiteral("long"), QStringLiteral("float"), QStringLiteral("boolean"),
                  QStringLiteral("set")};
    if (dataStore)
        t << QStringLiteral("double") << QStringLiteral("bytes");
    return t;
}

QList<Pref> parseSharedPreferences(const QByteArray &xml, QString *error)
{
    QList<Pref> out;
    QXmlStreamReader x(xml);
    Pref *set = nullptr;
    while (!x.atEnd()) {
        const auto token = x.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const QString tag = x.name().toString();
            const QString name = x.attributes().value(QLatin1String("name")).toString();
            const QString value = x.attributes().value(QLatin1String("value")).toString();
            if (tag == QLatin1String("map"))
                continue;
            if (set && tag == QLatin1String("string")) {
                QStringList items = set->value.toStringList();
                items << x.readElementText();
                set->value = items;
                continue;
            }
            Pref p;
            p.key = name;
            p.type = tag;
            if (tag == QLatin1String("string"))
                p.value = x.readElementText();
            else if (tag == QLatin1String("int"))
                p.value = value.toInt();
            else if (tag == QLatin1String("long"))
                p.value = value.toLongLong();
            else if (tag == QLatin1String("float"))
                p.value = double(value.toFloat());
            else if (tag == QLatin1String("boolean"))
                p.value = value == QLatin1String("true");
            else if (tag == QLatin1String("set"))
                p.value = QStringList();
            else if (tag == QLatin1String("null"))
                p.value = QVariant();
            else
                p.value = value;
            out << p;
            if (tag == QLatin1String("set"))
                set = &out.last();
        } else if (token == QXmlStreamReader::EndElement && x.name() == QLatin1String("set")) {
            set = nullptr;
        }
    }
    if (x.hasError() && error) {
        *error = tr("Not a SharedPreferences file: %1").arg(x.errorString());
        return {};
    }
    return out;
}

QByteArray writeSharedPreferences(const QList<Pref> &prefs)
{
    QString s = QStringLiteral("<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n");
    auto attr = [](const QString &v) { return v.toHtmlEscaped(); };
    for (const Pref &p : prefs) {
        const QString name = attr(p.key);
        if (p.type == QLatin1String("string")) {
            s += QStringLiteral("    <string name=\"%1\">%2</string>\n").arg(name, p.value.toString().toHtmlEscaped());
        } else if (p.type == QLatin1String("set")) {
            const QStringList items = p.value.toStringList();
            if (items.isEmpty()) {
                s += QStringLiteral("    <set name=\"%1\" />\n").arg(name);
                continue;
            }
            s += QStringLiteral("    <set name=\"%1\">\n").arg(name);
            for (const QString &i : items)
                s += QStringLiteral("        <string>%1</string>\n").arg(i.toHtmlEscaped());
            s += QStringLiteral("    </set>\n");
        } else if (p.type == QLatin1String("null")) {
            s += QStringLiteral("    <null name=\"%1\" />\n").arg(name);
        } else {
            QString v;
            if (p.type == QLatin1String("boolean"))
                v = p.value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
            else if (p.type == QLatin1String("float"))
                v = floatText(p.value.toDouble(), true);
            else
                v = p.value.toString();
            s += QStringLiteral("    <%1 name=\"%2\" value=\"%3\" />\n").arg(p.type, name, attr(v));
        }
    }
    s += QStringLiteral("</map>\n");
    return s.toUtf8();
}

QList<Pref> parseDataStore(const QByteArray &pb, QString *error)
{
    QList<Pref> out;
    QList<Field> entries;
    if (!fields(pb, &entries)) {
        if (error)
            *error = tr("Not a Preferences DataStore file");
        return {};
    }
    for (const Field &e : std::as_const(entries)) {
        if (e.number != 1 || e.wire != 2)
            continue;
        QList<Field> kv;
        if (!fields(e.bytes, &kv))
            continue;
        Pref p;
        QByteArray value;
        for (const Field &f : std::as_const(kv)) {
            if (f.number == 1 && f.wire == 2)
                p.key = QString::fromUtf8(f.bytes);
            else if (f.number == 2 && f.wire == 2)
                value = f.bytes;
        }
        QList<Field> v;
        if (!fields(value, &v) || v.isEmpty())
            continue;
        const Field &f = v.first();
        switch (f.number) {
        case 1: p.type = QStringLiteral("boolean"); p.value = f.varint != 0; break;
        case 2: {
            float fl;
            const quint32 bits = quint32(f.varint);
            std::memcpy(&fl, &bits, 4);
            p.type = QStringLiteral("float");
            p.value = double(fl);
            break;
        }
        case 3: p.type = QStringLiteral("int"); p.value = int(qint32(f.varint)); break;
        case 4: p.type = QStringLiteral("long"); p.value = qint64(f.varint); break;
        case 5: p.type = QStringLiteral("string"); p.value = QString::fromUtf8(f.bytes); break;
        case 6: {
            QList<Field> items;
            QStringList list;
            if (fields(f.bytes, &items))
                for (const Field &i : std::as_const(items))
                    if (i.number == 1 && i.wire == 2)
                        list << QString::fromUtf8(i.bytes);
            p.type = QStringLiteral("set");
            p.value = list;
            break;
        }
        case 7: {
            double d;
            std::memcpy(&d, &f.varint, 8);
            p.type = QStringLiteral("double");
            p.value = d;
            break;
        }
        case 8: p.type = QStringLiteral("bytes"); p.value = f.bytes; break;
        default: continue;
        }
        out << p;
    }
    return out;
}

QByteArray writeDataStore(const QList<Pref> &prefs)
{
    QByteArray out;
    for (const Pref &p : prefs) {
        QByteArray value;
        if (p.type == QLatin1String("boolean")) {
            writeTag(value, 1, 0);
            writeVarint(value, p.value.toBool() ? 1 : 0);
        } else if (p.type == QLatin1String("float")) {
            const float fl = float(p.value.toDouble());
            quint32 bits;
            std::memcpy(&bits, &fl, 4);
            writeTag(value, 2, 5);
            value.append(reinterpret_cast<const char *>(&bits), 4);
        } else if (p.type == QLatin1String("int")) {
            writeTag(value, 3, 0);
            writeVarint(value, quint64(qint64(p.value.toInt()))); // negative: ten bytes, as protobuf writes int32
        } else if (p.type == QLatin1String("long")) {
            writeTag(value, 4, 0);
            writeVarint(value, quint64(p.value.toLongLong()));
        } else if (p.type == QLatin1String("string")) {
            writeBytes(value, 5, p.value.toString().toUtf8());
        } else if (p.type == QLatin1String("set")) {
            QByteArray set;
            for (const QString &s : p.value.toStringList())
                writeBytes(set, 1, s.toUtf8());
            writeBytes(value, 6, set);
        } else if (p.type == QLatin1String("double")) {
            const double d = p.value.toDouble();
            writeTag(value, 7, 1);
            value.append(reinterpret_cast<const char *>(&d), 8);
        } else if (p.type == QLatin1String("bytes")) {
            writeBytes(value, 8, p.value.toByteArray());
        } else {
            continue;
        }
        QByteArray entry;
        writeBytes(entry, 1, p.key.toUtf8());
        writeBytes(entry, 2, value);
        writeBytes(out, 1, entry);
    }
    return out;
}

QString protobufText(const QByteArray &pb)
{
    QString out;
    dump(pb, 0, out);
    return out;
}

QString valueText(const Pref &p)
{
    if (p.type == QLatin1String("set")) {
        QJsonArray a;
        for (const QString &s : p.value.toStringList())
            a.append(s);
        return QString::fromUtf8(QJsonDocument(a).toJson(QJsonDocument::Compact));
    }
    if (p.type == QLatin1String("bytes"))
        return QString::fromLatin1(p.value.toByteArray().toHex(' '));
    if (p.type == QLatin1String("boolean"))
        return p.value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (p.type == QLatin1String("float"))
        return floatText(p.value.toDouble(), true);
    if (p.type == QLatin1String("double"))
        return floatText(p.value.toDouble(), false);
    if (p.type == QLatin1String("null"))
        return QStringLiteral("null");
    return p.value.toString();
}

bool setValue(Pref &p, const QString &type, const QString &input, QString *error)
{
    const QString text = type == QLatin1String("string") ? input : input.trimmed();
    bool ok = true;
    QVariant v;
    if (type == QLatin1String("string")) {
        v = text;
    } else if (type == QLatin1String("int")) {
        v = text.toInt(&ok);
    } else if (type == QLatin1String("long")) {
        v = text.toLongLong(&ok);
    } else if (type == QLatin1String("float") || type == QLatin1String("double")) {
        const double d = text.toDouble(&ok);
        v = type == QLatin1String("float") ? double(float(d)) : d;
    } else if (type == QLatin1String("boolean")) {
        ok = text == QLatin1String("true") || text == QLatin1String("false");
        v = text == QLatin1String("true");
    } else if (type == QLatin1String("set")) {
        const QJsonDocument d = QJsonDocument::fromJson(text.toUtf8());
        QStringList items;
        if (d.isArray()) {
            for (const QJsonValue &i : d.array()) {
                if (!i.isString())
                    ok = false;
                items << i.toString();
            }
        } else if (!text.startsWith(QLatin1Char('['))) {
            for (const QString &i : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
                items << i; // one per line
        } else {
            ok = false;
        }
        items.removeDuplicates(); // a set
        v = items;
    } else if (type == QLatin1String("bytes")) {
        QString hex = text;
        hex.remove(QLatin1Char(' '));
        const QByteArray b = QByteArray::fromHex(hex.toLatin1());
        ok = hex.size() % 2 == 0 && b.toHex().size() == hex.size();
        v = b;
    } else {
        ok = false;
    }
    if (!ok) {
        if (error)
            *error = type == QLatin1String("set")
                         ? tr("A string set is a JSON array of strings: [\"a\", \"b\"]")
                         : type == QLatin1String("boolean") ? tr("A boolean is true or false") : tr("\"%1\" is not a valid %2").arg(input, type);
        return false;
    }
    p.type = type;
    p.value = v;
    return true;
}

void list(QObject *owner, const QString &adb, const QString &serial, const QString &appId,
          const std::function<void(const QList<File> &, const QString &)> &done)
{
    const QString cmd = runAs(appId, QStringLiteral("find . -type f -exec stat -c %1 {} +").arg(shQuote(QStringLiteral("%s %Y %n"))));
    runAdb(owner, adb, {QStringLiteral("-s"), serial, QStringLiteral("shell"), cmd}, 30000,
           [appId, done](int code, const QByteArray &out, const QString &err) {
               const QString text = Platform::decodeOutput(out);
               QString error;
               QList<File> files = parseListing(text + QLatin1Char('\n') + err, appId, &error);
               if (error.isEmpty() && code != 0 && files.isEmpty())
                   error = code < 0 ? tr("adb did not answer") : explain(err.isEmpty() ? text.trimmed() : err, appId);
               done(files, error);
           });
}

void read(QObject *owner, const QString &adb, const QString &serial, const QString &appId, const QString &path,
          const std::function<void(const QByteArray &, const QString &)> &done)
{
    runAdb(owner, adb, {QStringLiteral("-s"), serial, QStringLiteral("exec-out"), runAs(appId, QStringLiteral("cat ") + shQuote(path))}, 180000,
           [appId, done](int code, const QByteArray &out, const QString &err) {
               if (out.startsWith("run-as:"))
                   done(QByteArray(), explain(QString::fromUtf8(out).section(QLatin1Char('\n'), 0, 0), appId));
               else if (code != 0)
                   done(QByteArray(), code < 0 ? tr("adb did not answer") : explain(err.isEmpty() ? QString::fromUtf8(out.left(300)).trimmed() : err, appId));
               else
                   done(out, QString());
           });
}

void write(QObject *owner, const QString &adb, const QString &serial, const QString &appId, const QString &path, const QByteArray &data,
           const std::function<void(const QString &, bool)> &done)
{
    // A named file (QTemporaryFile has no name on Linux until asked, and none after close()), removed at the end.
    const QString dir = AppPaths::cache(QStringLiteral("android"));
    QDir().mkpath(dir);
    const QString tag = QStringLiteral("%1").arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'));
    const QString local = dir + QStringLiteral("/app-data-upload-") + tag;
    {
        QFile f(local);
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
            f.close();
            QFile::remove(local);
            done(tr("Cannot write a temporary file in QODE's cache"), false);
            return;
        }
    }
    const QString remote = QStringLiteral("/data/local/tmp/qode-app-data-") + tag;
    const QStringList s{QStringLiteral("-s"), serial};
    auto wasRunning = std::make_shared<bool>(false);
    // The end, success or not: the local copy goes, and an app that was stopped for the write starts again.
    auto finish = [=](const QString &error) {
        QFile::remove(local);
        if (!*wasRunning) {
            done(error, false);
            return;
        }
        runAdb(owner, adb, s + QStringList{QStringLiteral("shell"), QStringLiteral("monkey -p %1 -c android.intent.category.LAUNCHER 1").arg(shQuote(appId))},
               30000, [done, error](int, const QByteArray &, const QString &) { done(error, true); });
    };
    auto copy = [=] {
        const QString line = runAs(appId, QStringLiteral("sh -c %1").arg(shQuote(QStringLiteral("cat %1 > %2").arg(shQuote(remote), shQuote(path)))))
                             + QStringLiteral(" && echo QODE_WRITTEN; rm -f ") + shQuote(remote);
        runAdb(owner, adb, s + QStringList{QStringLiteral("shell"), line}, 30000, [=](int, const QByteArray &out, const QString &err) {
            const QString text = Platform::decodeOutput(out);
            finish(text.contains(QLatin1String("QODE_WRITTEN")) ? QString() : explain(err.isEmpty() ? text.trimmed() : err, appId));
        });
    };
    auto push = [=] {
        runAdb(owner, adb, s + QStringList{QStringLiteral("push"), local, remote}, 60000, [=](int code, const QByteArray &out, const QString &err) {
            if (code != 0)
                finish(tr("adb push failed: %1").arg(err.isEmpty() ? QString::fromUtf8(out).trimmed() : err));
            else
                copy();
        });
    };
    // 1. Is it running?  2. Stop it.  3. Push.  4. Copy as the app.  5. Start it again.
    runAdb(owner, adb, s + QStringList{QStringLiteral("shell"), QStringLiteral("pidof ") + shQuote(appId)}, 15000,
           [=](int, const QByteArray &pidOut, const QString &) {
               *wasRunning = !pidOut.trimmed().isEmpty();
               if (!*wasRunning) {
                   push();
                   return;
               }
               runAdb(owner, adb, s + QStringList{QStringLiteral("shell"), QStringLiteral("am force-stop ") + shQuote(appId)}, 15000,
                      [push](int, const QByteArray &, const QString &) { push(); });
           });
}

void remove(QObject *owner, const QString &adb, const QString &serial, const QString &appId, const QString &path,
            const std::function<void(const QString &)> &done)
{
    const QString cmd = runAs(appId, QStringLiteral("rm -f ") + shQuote(path)) + QStringLiteral(" && echo QODE_REMOVED");
    runAdb(owner, adb, {QStringLiteral("-s"), serial, QStringLiteral("shell"), cmd}, 15000, [appId, done](int, const QByteArray &out, const QString &err) {
        const QString text = Platform::decodeOutput(out);
        done(text.contains(QLatin1String("QODE_REMOVED")) ? QString() : explain(err.isEmpty() ? text.trimmed() : err, appId));
    });
}

} // namespace AppData

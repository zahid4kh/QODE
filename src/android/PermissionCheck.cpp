#include "android/PermissionCheck.h"

#include <QRegularExpression>

namespace PermissionCheck {
namespace {

struct Rule {
    const char *name;        // in variable names
    const char *permissions; // space-separated short names
    bool runtime;
    int minApi;
    const char *pattern;     // the API (group 1 when there is one)
    const char *mustMention;    // the file must also mention this (a type), or null
};

// Kept to calls that always need the permission; a name that other code uses too needs `mustMention`.
const Rule kRules[] = {
    {"camera", "CAMERA", true, 0, R"re(\b(openCamera)\s*\(|\b(Camera\.open)\s*\(|\b(ProcessCameraProvider)\b|\b(LifecycleCameraController)\b)re", nullptr},
    {"microphone", "RECORD_AUDIO", true, 0, R"re(\b(AudioRecord)\s*[(.]|\b(setAudioSource)\s*\(|\b(createSpeechRecognizer)\s*\()re", nullptr},
    {"location", "ACCESS_FINE_LOCATION ACCESS_COARSE_LOCATION", true, 0,
     R"re(\b(requestLocationUpdates)\s*\(|\b(getLastKnownLocation)\s*\(|\b(getCurrentLocation)\s*\(|\.(lastLocation)\b|\b(getLastLocation)\s*\()re",
     R"re(\b(?:LocationManager|FusedLocationProviderClient|LocationServices)\b)re"},
    {"contacts", "READ_CONTACTS", true, 0, R"re(\b(ContactsContract)\.)re", nullptr},
    {"calendar", "READ_CALENDAR", true, 0, R"re(\b(CalendarContract)\.)re", nullptr},
    {"phoneCall", "CALL_PHONE", true, 0, R"re(\b(ACTION_CALL)\b)re", nullptr},
    {"sms", "SEND_SMS", true, 0, R"re(\b(SmsManager)\b)re", nullptr},
    {"notification", "POST_NOTIFICATIONS", true, 33, R"re(\.(notify)\s*\()re", R"re(\bNotificationManager(?:Compat)?\b)re"},
    {"bluetoothConnect", "BLUETOOTH_CONNECT", true, 31, R"re(\b(connectGatt)\s*\(|\b(bondedDevices)\b|\b(getBondedDevices)\s*\()re", nullptr},
    {"bluetoothScan", "BLUETOOTH_SCAN", true, 31, R"re(\b(startDiscovery)\s*\(|\.(startScan)\s*\()re", R"re(\bBluetooth\w*\b)re"},
    {"internet", "INTERNET", false, 0,
     R"re(\b(HttpURLConnection)\b|\b(openConnection)\s*\(|\b(OkHttpClient)\b|\b(Retrofit)\.Builder\b|\b(HttpClient)\s*[({]|\b(loadUrl)\s*\(|\b(newRequestQueue)\s*\()re",
     nullptr},
    {"networkState", "ACCESS_NETWORK_STATE", false, 0,
     R"re(\b(activeNetwork)\b|\b(getActiveNetwork)\s*\(|\b(activeNetworkInfo)\b|\b(getActiveNetworkInfo)\s*\(|\b(registerDefaultNetworkCallback)\s*\(|\b(getNetworkCapabilities)\s*\()re",
     nullptr},
    {"vibrate", "VIBRATE", false, 0, R"re(\.(vibrate)\s*\()re", R"re(\bVibrator(?:Manager)?\b)re"},
    {"wakeLock", "WAKE_LOCK", false, 0, R"re(\b(newWakeLock)\s*\()re", nullptr},
    {"foregroundService", "FOREGROUND_SERVICE", false, 0, R"re(\b(startForeground)\s*\()re", nullptr},
    {"biometric", "USE_BIOMETRIC", false, 0, R"re(\b(BiometricPrompt)\b)re", nullptr},
};

// The text with comments and string contents blanked (same offsets, line breaks kept).
QString masked(const QString &text, bool kotlin)
{
    QString out = text;
    const int n = int(text.size());
    auto blank = [&out](int from, int to) {
        for (int i = from; i < to; ++i)
            if (out.at(i) != QLatin1Char('\n'))
                out[i] = QLatin1Char(' ');
    };
    for (int i = 0; i < n; ++i) {
        const QChar c = text.at(i);
        const QChar next = i + 1 < n ? text.at(i + 1) : QChar();
        if (c == QLatin1Char('/') && next == QLatin1Char('/')) {
            int e = int(text.indexOf(QLatin1Char('\n'), i));
            e = e < 0 ? n : e;
            blank(i, e);
            i = e;
        } else if (c == QLatin1Char('/') && next == QLatin1Char('*')) {
            int e = int(text.indexOf(QLatin1String("*/"), i + 2));
            e = e < 0 ? n : e + 2;
            blank(i, e);
            i = e - 1;
        } else if (c == QLatin1Char('"')) {
            if (kotlin && QStringView(text).mid(i, 3) == QLatin1String("\"\"\"")) {
                int e = int(text.indexOf(QLatin1String("\"\"\""), i + 3));
                e = e < 0 ? n : e;
                blank(i + 3, e);
                i = e + 2;
                continue;
            }
            int j = i + 1;
            for (; j < n && text.at(j) != QLatin1Char('"') && text.at(j) != QLatin1Char('\n'); ++j)
                if (text.at(j) == QLatin1Char('\\'))
                    ++j;
            blank(i + 1, qMin(j, n));
            i = j;
        } else if (c == QLatin1Char('\'')) {
            int j = i + 1;
            for (; j < n && text.at(j) != QLatin1Char('\'') && text.at(j) != QLatin1Char('\n'); ++j)
                if (text.at(j) == QLatin1Char('\\'))
                    ++j;
            blank(i + 1, qMin(j, n));
            i = j;
        }
    }
    return out;
}

QString capitalized(const QString &s)
{
    return s.isEmpty() ? s : s.at(0).toUpper() + s.mid(1);
}

QString versionCode(int api)
{
    switch (api) {
    case 31: return QStringLiteral("Build.VERSION_CODES.S");
    case 33: return QStringLiteral("Build.VERSION_CODES.TIRAMISU");
    default: return QString::number(api);
    }
}

// The blocks enclosing `offset`, outermost first: where each `{` is and the declaration text before it.
struct Block {
    int open;       // the '{'
    QString header; // masked text since the previous '{', '}' or ';'
};

QList<Block> enclosing(const QString &m, int offset)
{
    QList<Block> stack;
    int headerStart = 0;
    for (int i = 0; i < offset && i < m.size(); ++i) {
        const QChar c = m.at(i);
        if (c == QLatin1Char('{')) {
            stack << Block{i, m.mid(headerStart, i - headerStart)};
            headerStart = i + 1;
        } else if (c == QLatin1Char('}')) {
            if (!stack.isEmpty())
                stack.removeLast();
            headerStart = i + 1;
        } else if (c == QLatin1Char(';')) {
            headerStart = i + 1;
        }
    }
    return stack;
}

bool isFunctionHeader(const QString &header, bool kotlin)
{
    if (kotlin) {
        static const QRegularExpression fun(QStringLiteral(R"re(\bfun\b[^=]*\)\s*(?::\s*[\w.<>?, ]+)?\s*$)re"));
        return fun.match(header).hasMatch();
    }
    static const QRegularExpression method(QStringLiteral(R"re(\w+\s*\([^()]*\)\s*(?:throws\s+[\w.,\s]+)?\s*$)re"));
    static const QRegularExpression control(QStringLiteral(R"re(\b(?:if|for|while|switch|catch|synchronized|else|try|do)\b\s*(?:\([^()]*\))?\s*$)re"));
    return method.match(header).hasMatch() && !control.match(header).hasMatch();
}

int componentClass(const QList<Block> &blocks, bool kotlin, Context *kind)
{
    static const QRegularExpression ktSuper(QStringLiteral(R"re(\bclass\b[^:]*:\s*[^{]*?\b\w*(Activity|Fragment)\s*\()re"));
    static const QRegularExpression javaSuper(QStringLiteral(R"re(\bclass\b[^{]*\bextends\s+[\w.]*?(Activity|Fragment)\b)re"));
    for (int i = int(blocks.size()) - 1; i >= 0; --i) {
        const QRegularExpressionMatch m = (kotlin ? ktSuper : javaSuper).match(blocks.at(i).header);
        if (m.hasMatch()) {
            *kind = m.captured(1) == QLatin1String("Activity") ? Context::Activity : Context::Fragment;
            return i;
        }
        if (blocks.at(i).header.contains(QRegularExpression(QStringLiteral(R"re(\b(?:class|object|interface)\b)re"))))
            return -1; // another class is closer
    }
    return -1;
}

int composableBlock(const QList<Block> &blocks)
{
    // The outermost composable scope around the code: a @Composable function, or setContent's content.
    static const QRegularExpression setContent(QStringLiteral(R"re(\bsetContent\s*$)re"));
    for (int i = 0; i < blocks.size(); ++i) {
        const QString &h = blocks.at(i).header;
        if ((h.contains(QLatin1String("@Composable")) && h.contains(QRegularExpression(QStringLiteral(R"re(\bfun\b)re"))))
            || setContent.match(h).hasMatch())
            return i;
    }
    return -1;
}

int lineStart(const QString &text, int pos)
{
    return int(text.lastIndexOf(QLatin1Char('\n'), qMax(0, pos - 1))) + 1;
}

QString indentOf(const QString &text, int pos)
{
    const int start = lineStart(text, pos);
    int i = start;
    while (i < text.size() && (text.at(i) == QLatin1Char(' ') || text.at(i) == QLatin1Char('\t')))
        ++i;
    return text.mid(start, i - start);
}

QString indentUnit(const QString &text)
{
    return text.contains(QLatin1String("\n\t")) && !text.contains(QLatin1String("\n    ")) ? QStringLiteral("\t") : QStringLiteral("    ");
}

QString indented(const QStringList &lines, const QString &indent)
{
    QString out;
    for (const QString &l : lines)
        out += (l.isEmpty() ? QString() : indent + l) + QLatin1Char('\n');
    return out;
}

} // namespace

QList<Use> find(const QString &text, bool kotlin)
{
    QList<Use> out;
    const QString m = masked(text, kotlin);
    for (const Rule &r : kRules) {
        if (r.mustMention && !QRegularExpression(QString::fromLatin1(r.mustMention)).match(m).hasMatch())
            continue;
        const QRegularExpression re(QString::fromLatin1(r.pattern));
        for (QRegularExpressionMatchIterator it = re.globalMatch(m); it.hasNext();) {
            const QRegularExpressionMatch match = it.next();
            int group = 0;
            for (int g = 1; g <= match.lastCapturedIndex(); ++g)
                if (match.capturedStart(g) >= 0) {
                    group = g;
                    break;
                }
            Use u;
            u.start = int(match.capturedStart(group));
            u.length = int(match.capturedLength(group));
            u.api = match.captured(group);
            u.name = QString::fromLatin1(r.name);
            u.permissions = QString::fromLatin1(r.permissions).split(QLatin1Char(' '));
            u.runtime = r.runtime;
            u.minApi = r.minApi;
            // An import line names the class without using it.
            const int ls = lineStart(m, u.start);
            if (QStringView(m).mid(ls, u.start - ls).trimmed().startsWith(QLatin1String("import")))
                continue;
            out << u;
        }
    }
    std::sort(out.begin(), out.end(), [](const Use &a, const Use &b) { return a.start < b.start; });
    return out;
}

QSet<QString> declared(const QString &manifestText)
{
    QSet<QString> out;
    static const QRegularExpression re(QStringLiteral(R"re(<uses-permission(?:-sdk-23)?\b[^>]*?\bandroid:name\s*=\s*"([^"]+)")re"));
    for (QRegularExpressionMatchIterator it = re.globalMatch(manifestText); it.hasNext();) {
        QString name = it.next().captured(1).trimmed();
        if (name.startsWith(QLatin1String("android.permission.")))
            name = name.mid(19);
        out.insert(name);
    }
    return out;
}

QList<Insert> manifestInserts(const QString &manifestText, const QStringList &permissions)
{
    const QSet<QString> have = declared(manifestText);
    QStringList missing;
    for (const QString &p : permissions)
        if (!have.contains(p) && !missing.contains(p))
            missing << p;
    if (missing.isEmpty() || !manifestText.contains(QLatin1String("<manifest")))
        return {};
    // After the last uses-permission line, else before <application> (with a blank line), else before </manifest>.
    static const QRegularExpression perm(QStringLiteral(R"re(<uses-permission(?:-sdk-23)?\b[^>]*>)re"));
    int after = -1;
    for (QRegularExpressionMatchIterator it = perm.globalMatch(manifestText); it.hasNext();)
        after = int(it.next().capturedEnd());
    QStringList lines;
    for (const QString &p : missing)
        lines << QStringLiteral("<uses-permission android:name=\"android.permission.%1\" />").arg(p);
    if (after >= 0) {
        const int eol = int(manifestText.indexOf(QLatin1Char('\n'), after));
        const int pos = eol < 0 ? int(manifestText.size()) : eol + 1;
        return {Insert{pos, indented(lines, indentOf(manifestText, after - 1))}};
    }
    int anchor = int(manifestText.indexOf(QLatin1String("<application")));
    const bool beforeApplication = anchor >= 0;
    if (!beforeApplication)
        anchor = int(manifestText.indexOf(QLatin1String("</manifest>")));
    if (anchor < 0)
        return {};
    const int pos = lineStart(manifestText, anchor);
    QString indent = indentOf(manifestText, anchor);
    if (!beforeApplication)
        indent += indentUnit(manifestText);
    return {Insert{pos, indented(lines, indent) + (beforeApplication ? QStringLiteral("\n") : QString())}};
}

Context contextAt(const QString &text, int offset, bool kotlin)
{
    const QList<Block> blocks = enclosing(masked(text, kotlin), offset);
    if (kotlin && composableBlock(blocks) >= 0)
        return Context::Composable;
    Context kind = Context::None;
    const int cls = componentClass(blocks, kotlin, &kind);
    // Inside a member function of that class (not in a property's initializer).
    for (int i = cls + 1; cls >= 0 && i < blocks.size(); ++i)
        if (isFunctionHeader(blocks.at(i).header, kotlin))
            return kind;
    return Context::None;
}

QList<Insert> importInserts(const QString &text, const QStringList &imports, bool kotlin)
{
    QStringList wanted;
    for (const QString &imp : imports) {
        const QString pkg = imp.section(QLatin1Char('.'), 0, -2);
        const QRegularExpression has(QStringLiteral(R"re(^\s*import\s+(?:%1|%2\.\*)\s*;?\s*$)re")
                                         .arg(QRegularExpression::escape(imp), QRegularExpression::escape(pkg)),
                                     QRegularExpression::MultilineOption);
        if (!has.match(text).hasMatch() && !wanted.contains(imp))
            wanted << imp;
    }
    if (wanted.isEmpty())
        return {};
    QString lines;
    for (const QString &imp : std::as_const(wanted))
        lines += QStringLiteral("import %1%2\n").arg(imp, kotlin ? QString() : QStringLiteral(";"));
    static const QRegularExpression importLine(QStringLiteral(R"re(^[ \t]*import\s+[^\n]*\n?)re"), QRegularExpression::MultilineOption);
    int after = -1;
    for (QRegularExpressionMatchIterator it = importLine.globalMatch(text); it.hasNext();)
        after = int(it.next().capturedEnd());
    if (after >= 0) {
        if (after > 0 && text.at(after - 1) != QLatin1Char('\n'))
            lines.prepend(QLatin1Char('\n'));
        return {Insert{after, lines}};
    }
    static const QRegularExpression packageLine(QStringLiteral(R"re(^[ \t]*package\s+[^\n]*\n?)re"), QRegularExpression::MultilineOption);
    const QRegularExpressionMatch p = packageLine.match(text);
    if (p.hasMatch())
        return {Insert{int(p.capturedEnd()), (p.captured().endsWith(QLatin1Char('\n')) ? QStringLiteral("\n") : QStringLiteral("\n\n")) + lines}};
    return {Insert{0, lines + QLatin1Char('\n')}};
}

QList<Insert> runtimeInserts(const QString &text, const Use &use, bool kotlin)
{
    if (!use.runtime)
        return {};
    const QString m = masked(text, kotlin);
    const QList<Block> blocks = enclosing(m, use.start);
    const QString unit = indentUnit(text);
    const QString Name = capitalized(use.name);
    const bool many = use.permissions.size() > 1;
    QStringList perms;
    for (const QString &p : use.permissions)
        perms << QStringLiteral("Manifest.permission.") + p;
    QStringList imports{QStringLiteral("android.Manifest"), QStringLiteral("android.content.pm.PackageManager"),
                        QStringLiteral("androidx.core.content.ContextCompat"), QStringLiteral("androidx.activity.result.contract.ActivityResultContracts")};
    if (use.minApi > 0)
        imports << QStringLiteral("android.os.Build");
    auto check = [](const QString &context, const QString &perm, bool grantedTest) {
        return QStringLiteral("ContextCompat.checkSelfPermission(%1, %2) %3 PackageManager.PERMISSION_GRANTED")
            .arg(context, perm, grantedTest ? QStringLiteral("==") : QStringLiteral("!="));
    };
    // The condition as lines: "A ||" / "B" (granted) or "A &&" / "B" (not granted), with the API level test first.
    auto condition = [&](const QString &context, bool grantedTest) {
        QStringList lines;
        const QString join = grantedTest ? QStringLiteral(" ||") : QStringLiteral(" &&");
        if (use.minApi > 0)
            lines << QStringLiteral("Build.VERSION.SDK_INT %1 %2").arg(grantedTest ? QStringLiteral("<") : QStringLiteral(">="), versionCode(use.minApi));
        for (const QString &p : std::as_const(perms))
            lines << check(context, p, grantedTest);
        for (int i = 0; i + 1 < lines.size(); ++i)
            lines[i] += join;
        return lines;
    };
    const QString contract = many ? QStringLiteral("RequestMultiplePermissions()") : QStringLiteral("RequestPermission()");
    const QString launchArg = many ? (kotlin ? QStringLiteral("arrayOf(%1)") : QStringLiteral("new String[]{%1}")).arg(perms.join(QStringLiteral(", "))) : perms.first();
    QList<Insert> out;

    Context kind = Context::None;
    const int compose = kotlin ? composableBlock(blocks) : -1;
    if (compose >= 0) {
        // State and launcher at the top of the composable scope, the request launched once.
        const int open = blocks.at(compose).open;
        if (QStringView(text).mid(open, use.start - open).contains(QStringLiteral("has%1Permission").arg(Name)))
            return {}; // this scope asks already
        const QString indent = indentOf(text, open) + unit;
        QStringList lines;
        static const QRegularExpression contextVal(QStringLiteral(R"re(\bval\s+context\s*=\s*LocalContext\.current)re"));
        const int close = int(m.indexOf(QLatin1Char('}'), use.start)); // enough to see the scope's own lines
        if (!contextVal.match(text.mid(open, qMax(0, close - open))).hasMatch())
            lines << QStringLiteral("val context = LocalContext.current");
        lines << QStringLiteral("var has%1Permission by remember {").arg(Name);
        const QStringList cond = condition(QStringLiteral("context"), true);
        if (cond.size() == 1) {
            lines << unit + QStringLiteral("mutableStateOf(%1)").arg(cond.first());
        } else {
            lines << unit + QStringLiteral("mutableStateOf(");
            for (const QString &c : cond)
                lines << unit + unit + c;
            lines << unit + QStringLiteral(")");
        }
        lines << QStringLiteral("}")
              << QStringLiteral("val %1PermissionLauncher = rememberLauncherForActivityResult(ActivityResultContracts.%2) { %3 ->")
                     .arg(use.name, contract, many ? QStringLiteral("results") : QStringLiteral("granted"))
              << unit + QStringLiteral("has%1Permission = %2").arg(Name, many ? QStringLiteral("results.values.any { it }") : QStringLiteral("granted"))
              << QStringLiteral("}")
              << QStringLiteral("LaunchedEffect(Unit) {")
              << unit + QStringLiteral("if (!has%1Permission) %2PermissionLauncher.launch(%3)").arg(Name, use.name, launchArg)
              << QStringLiteral("}");
        QString block = indented(lines, indent);
        block.chop(1);
        out << Insert{open + 1, QLatin1Char('\n') + block};
        imports << QStringLiteral("androidx.activity.compose.rememberLauncherForActivityResult") << QStringLiteral("androidx.compose.ui.platform.LocalContext")
                << QStringLiteral("androidx.compose.runtime.LaunchedEffect") << QStringLiteral("androidx.compose.runtime.getValue")
                << QStringLiteral("androidx.compose.runtime.mutableStateOf") << QStringLiteral("androidx.compose.runtime.remember")
                << QStringLiteral("androidx.compose.runtime.setValue");
    } else if (const int cls = componentClass(blocks, kotlin, &kind); cls >= 0 && contextAt(text, use.start, kotlin) != Context::None) {
        // The function checks the permission before the call already.
        for (int i = int(blocks.size()) - 1; i > cls; --i)
            if (isFunctionHeader(blocks.at(i).header, kotlin)) {
                const QStringView before = QStringView(m).mid(blocks.at(i).open, use.start - blocks.at(i).open);
                if (before.contains(QLatin1String("checkSelfPermission")) && before.contains(QStringLiteral("Manifest.permission.") + use.permissions.first()))
                    return {};
                break;
            }
        const QString context = kind == Context::Activity ? QStringLiteral("this") : QStringLiteral("requireContext()");
        const QString launcher = QStringLiteral("request%1Permission").arg(Name);
        // The launcher: a property of the class (registerForActivityResult must run before the component starts).
        if (!text.contains(launcher)) {
            const int open = blocks.at(cls).open;
            const QString indent = indentOf(text, open) + unit;
            QStringList lines;
            if (kotlin) {
                lines << QStringLiteral("private val %1 =").arg(launcher)
                      << unit + QStringLiteral("registerForActivityResult(ActivityResultContracts.%1) { %2 ->").arg(contract, many ? QStringLiteral("results") : QStringLiteral("granted"))
                      << unit + unit + QStringLiteral("// %1: the user's answer; run what needs the permission again from here").arg(many ? QStringLiteral("results") : QStringLiteral("granted"))
                      << unit + QStringLiteral("}");
            } else {
                lines << QStringLiteral("private final ActivityResultLauncher<%1> %2 =").arg(many ? QStringLiteral("String[]") : QStringLiteral("String"), launcher)
                      << unit + unit + QStringLiteral("registerForActivityResult(new ActivityResultContracts.%1, %2 -> {").arg(contract, many ? QStringLiteral("results") : QStringLiteral("granted"))
                      << unit + unit + unit + QStringLiteral("// %1: the user's answer; run what needs the permission again from here").arg(many ? QStringLiteral("results") : QStringLiteral("granted"))
                      << unit + unit + QStringLiteral("});");
                imports << QStringLiteral("androidx.activity.result.ActivityResultLauncher");
            }
            out << Insert{open + 1, QLatin1Char('\n') + indented(lines, indent)};
        }
        // The check before the statement: ask and leave when it is not granted.
        QString exit = kotlin ? QStringLiteral("return") : QStringLiteral("return;");
        if (kotlin && !blocks.isEmpty() && !isFunctionHeader(blocks.last().header, true)) {
            // In a lambda: `return@setOnClickListener` (the function it is passed to), when there is one.
            static const QRegularExpression label(QStringLiteral(R"re((\w+)\s*(?:\([^()]*\))?\s*$)re"));
            const QRegularExpressionMatch lm = label.match(blocks.last().header);
            exit = lm.hasMatch() ? QStringLiteral("return@") + lm.captured(1) : QString();
        }
        const int at = lineStart(text, use.start);
        const QString indent = indentOf(text, use.start);
        QStringList lines;
        const QStringList cond = condition(context, false);
        for (int i = 0; i < cond.size(); ++i)
            lines << (i == 0 ? QStringLiteral("if (") : kotlin ? unit : unit + unit) + cond.at(i) + (i + 1 == cond.size() ? QStringLiteral(") {") : QString());
        lines << unit + launcher + QStringLiteral(".launch(%1)%2").arg(launchArg, kotlin ? QString() : QStringLiteral(";"));
        if (!exit.isEmpty())
            lines << unit + exit;
        lines << QStringLiteral("}");
        out << Insert{at, indented(lines, indent)};
    } else {
        return {};
    }
    out += importInserts(text, imports, kotlin);
    std::sort(out.begin(), out.end(), [](const Insert &a, const Insert &b) { return a.position < b.position; });
    return out;
}

} // namespace PermissionCheck

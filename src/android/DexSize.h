#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

// What each class of a dex file costs (Qt Core), for the build size report. A class owns its class_def, its
// class_data_item, the code of its methods (code_item: instructions, try blocks, handlers), its static values and the
// method / field ids it declares; the rest of the file (strings, types, prototypes, the map, the header) is shared and
// split between the classes in proportion to what they own, so the sizes add up to the file's size. An estimate (the
// same string can be used by many classes), good for comparing libraries, as Android Studio's APK Analyzer's
// "defined" sizes.
namespace DexSize {

struct Class {
    QString name;    // "com.app.data.User", "a.b" (as in the file: obfuscated in a shrunk build)
    qint64 size = 0; // bytes of the file, shared part included
    int methods = 0; // methods it defines
};

// The classes of `dex`; empty with `error` set when it is no dex file.
QList<Class> classes(const QByteArray &dex, QString *error = nullptr);

} // namespace DexSize

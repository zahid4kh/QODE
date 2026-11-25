#pragma once

#include <QIcon>
#include <QString>

// Type-aware icons for files and folders (explorer, tabs, Quick Open, search results): a Lucide glyph per
// kind of file, tinted with a colour from the active theme.
namespace FileIcons {

QIcon forFile(const QString &fileName); // by file name / extension; generic file icon when unknown
QIcon folder();
QIcon module(bool app); // a Gradle module in the Android view: the phone for an application, else a package box
QIcon javaPackage();    // a Java / Kotlin package in the Android view

// Whose logo application.yaml / .yml / .properties / .conf carry: Spring's by default, Ktor's in a Ktor project
// (where application.conf is the HOCON configuration too). True when it changed (views then repaint).
enum class ConfigBrand { Spring, Ktor };
bool setConfigBrand(ConfigBrand brand);

// In an Android project AndroidManifest.xml and the source sets' res/ folders (<module>/src/<set>/res) carry the Android
// robot in its brand colour. True when it changed.
bool setAndroid(bool on);
QIcon forFolder(const QString &path); // folder(), or the robot for a res/ folder of an Android project

} // namespace FileIcons

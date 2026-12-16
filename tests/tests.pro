# QODE's test suites (QtTest, headless): scripts/test.sh builds QODE, then this, then runs build/tests/qode_tests.
#
# The suites link the object files of the normal build in ../build (everything but main.o) instead of compiling QODE a
# second time, so only the test files are compiled here. qmake reads that list when it runs: scripts/test.sh runs qmake
# each time, so a new source file in QODE.pro is picked up. Linux only for now (object files are .o).
lessThan(QT_MAJOR_VERSION, 6): error("QODE requires Qt 6 - build with qmake6.")

# The same modules as QODE.pro, so the objects find every symbol they need.
QT += core gui widgets network testlib
qtHaveModule(multimedia): QT += multimedia multimediawidgets
!no_webengine:qtHaveModule(webenginewidgets): QT += webenginewidgets
!win32:qtHaveModule(dbus): QT += dbus

CONFIG += c++17 warn_on console
CONFIG -= app_bundle
TEMPLATE = app
TARGET = qode_tests
DEFINES += QT_DEPRECATED_WARNINGS QT_NO_CAST_TO_ASCII QT_NO_CAST_FROM_BYTEARRAY

INCLUDEPATH += $$PWD/../src $$PWD

isEmpty(QODE_BUILD): QODE_BUILD = $$OUT_PWD/..
QODE_OBJECTS = $$files($$QODE_BUILD/.obj/*.o)
QODE_OBJECTS -= $$QODE_BUILD/.obj/main.o
isEmpty(QODE_OBJECTS): error("No object files in $$QODE_BUILD/.obj: build QODE first (scripts/compile.sh).")
LIBS += $$QODE_OBJECTS
POST_TARGETDEPS += $$QODE_OBJECTS # relink when QODE was rebuilt
unix: LIBS += -lz # after the objects that use it

SOURCES += \
    $$PWD/main.cpp \
    $$PWD/TestSupport.cpp \
    $$PWD/FakeClaude.cpp \
    $$PWD/TestSmoke.cpp \
    $$PWD/TestChatEdits.cpp \
    $$PWD/TestChatFeatures.cpp \
    $$PWD/TestGhostText.cpp \
    $$PWD/TestInlineEdit.cpp \
    $$PWD/TestSelection.cpp \
    $$PWD/TestWelcome.cpp \
    $$PWD/TestLsp.cpp \
    $$PWD/TestMeaningSearch.cpp \
    $$PWD/TestMcp.cpp \
    $$PWD/TestAndroidDevice.cpp \
    $$PWD/TestAndroidPure.cpp \
    $$PWD/FakeMcpHttp.cpp

HEADERS += \
    $$PWD/Suites.h \
    $$PWD/TestSupport.h \
    $$PWD/FakeClaude.h \
    $$PWD/FakeMcpHttp.h

OBJECTS_DIR = $$OUT_PWD/.obj
MOC_DIR = $$OUT_PWD/.moc
RCC_DIR = $$OUT_PWD/.rcc

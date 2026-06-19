TEMPLATE = lib
TARGET = noctaliascratchpad
QT += qml quick widgets
CONFIG += qt plugin c++17

DESTDIR = $$OUT_PWD/NoctaliaScratchpad

HEADERS += $$PWD/src/noctaliascratchpad_plugin.h \
           $$PWD/src/ScratchpadEdit.h

SOURCES += $$PWD/src/noctaliascratchpad_plugin.cpp \
           $$PWD/src/ScratchpadEdit.cpp

OTHER_FILES += src/qmldir

# Copie le qmldir à côté du plugin dans DESTDIR (pour un import direct depuis l'arbre de build).
QMAKE_POST_LINK = $$QMAKE_COPY $$PWD/src/qmldir $$DESTDIR

#########################################
## INSTALLS
#########################################
INSTALL_DIR = $$[QT_INSTALL_QML]
PLUGIN_IMPORT_PATH = NoctaliaScratchpad

target.path = $$INSTALL_DIR/$$PLUGIN_IMPORT_PATH

qmldir.files += $$PWD/src/qmldir
qmldir.path += $$INSTALL_DIR/$$PLUGIN_IMPORT_PATH

INSTALLS += target qmldir

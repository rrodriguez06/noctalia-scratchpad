#ifndef NOCTALIASCRATCHPAD_PLUGIN_H
#define NOCTALIASCRATCHPAD_PLUGIN_H

#include <QQmlExtensionPlugin>

// Plugin Qt Quick du module `NoctaliaScratchpad` (éditeur computationnel du Noctalia Deck).
// Construit en qmake6 et installé dans $$[QT_INSTALL_QML]/NoctaliaScratchpad/ (cf. .pro),
// sur le modèle du fork qmltermwidget-noctalia.
class NoctaliaScratchpadPlugin : public QQmlExtensionPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "io.noctalia.scratchpad.NoctaliaScratchpad")

public:
    void registerTypes(const char *uri) override;
};

#endif // NOCTALIASCRATCHPAD_PLUGIN_H

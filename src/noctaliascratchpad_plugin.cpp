#include "noctaliascratchpad_plugin.h"

#include "ScratchpadEdit.h"

#include <qqml.h>

void NoctaliaScratchpadPlugin::registerTypes(const char *uri)
{
    // @uri NoctaliaScratchpad
    qmlRegisterType<ScratchpadEdit>(uri, 1, 0, "ScratchpadEdit");
}

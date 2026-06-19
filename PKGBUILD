# Maintainer: rrodriguez06
# Module Qt Quick `NoctaliaScratchpad` : éditeur computationnel custom (inlays façon VSCode + qalc)
# pour la tab « scratchpad » du plugin Noctalia Deck.
#
# Installer / mettre à jour :
#   cd noctalia-scratchpad && makepkg -si
# (mise à jour ultérieure : git pull --rebase && makepkg -si)
pkgname=noctalia-scratchpad
pkgver=0.cf632bb3
pkgrel=1
pkgdesc="Éditeur computationnel (inlays + qalc) pour le Noctalia Deck"
arch=('x86_64')
url="https://github.com/rrodriguez06/noctalia-scratchpad"
license=('MIT')
depends=('qt6-base' 'qt6-declarative')
makedepends=('git')

pkgver() {
  # Version = HASH du code source (et NON le HEAD git) : toute modif des sources change la version, donc
  # `makepkg -si` reconstruit + réinstalle automatiquement — même si le dossier n'est pas tracké dans git.
  # (Avant, pkgver suivait le HEAD du repo ; un round sans commit gardait la même version → makepkg
  #  refusait de reconstruire et réinstallait l'ancien .so.)
  cd "$startdir"
  printf "0.%s" "$(cat src/ScratchpadEdit.h src/ScratchpadEdit.cpp \
                       src/noctaliascratchpad_plugin.h src/noctaliascratchpad_plugin.cpp \
                       noctaliascratchpad.pro 2>/dev/null | md5sum | cut -c1-8)"
}

build() {
  # build hors-source ($srcdir) → ne pollue pas le clone
  cd "$srcdir"
  qmake6 "$startdir/noctaliascratchpad.pro"
  make
}

package() {
  cd "$srcdir"
  make INSTALL_ROOT="$pkgdir" install
}

# Maintainer: Dhruv <gnuslashdhruv@codeberg.org>

pkgname=endpaper-git
pkgver=0.1.0.r38.gb80ff9f
pkgrel=1
pkgdesc="Collect KMail emails, Miniflux entries, and RSS feeds into e-ink EPUB books (Qt Widgets GUI and TUI)"
arch=('x86_64')
url="https://github.com/dhruvmittal/endpaper"
license=('GPL-3.0-or-later')
depends=(
  'akonadi'
  'akonadi-mime'
  'curl'
  'gcc-libs'
  'glibc'
  'kconfig'
  'kcoreaddons'
  'kitemmodels'
  'kmime'
  'lexbor'
  'libzip'
  'pugixml'
  'qt6-base'
  'sqlite'
)
makedepends=(
  'cmake'
  'extra-cmake-modules'
  'git'
  'ninja'
  'nlohmann-json'
  'pkgconf'
)
optdepends=(
  'breeze-icons: fallback KDE icon theme'
  'kdepim-runtime: Akonadi mail sync agents for KMail'
  'plasma-integration: KDE Plasma theme and global menu integration'
)
provides=('endpaper')
conflicts=('endpaper')
source=(
  "$pkgname::git+https://github.com/dhruvmittal/endpaper.git#branch=clean-up"
  "FTXUI::git+https://github.com/ArthurSonzogni/FTXUI.git"
)
sha256sums=('SKIP' 'SKIP')

pkgver() {
  cd "$pkgname"
  if git describe --long --tags >/dev/null 2>&1; then
    git describe --long --tags --abbrev=7 | sed 's/^v//;s/\([^-]*-g\)/r\1/;s/-/./g'
  else
    printf "0.1.0.r%s.g%s" "$(git rev-list --count HEAD)" "$(git rev-parse --short=7 HEAD)"
  fi
}

build() {
  rm -rf "$srcdir/build"
  cmake -B build -S "$pkgname" -G Ninja \
    -DCMAKE_BUILD_TYPE=None \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_DISABLE_FIND_PACKAGE_ftxui=ON \
    -DFETCHCONTENT_SOURCE_DIR_FTXUI="$srcdir/FTXUI" \
    -DFTXUI_ENABLE_INSTALL=OFF \
    -DBUILD_TESTS=ON \
    -Wno-author
  cmake --build build
}

check() {
  ctest --test-dir build --output-on-failure
}

package() {
  DESTDIR="$pkgdir" cmake --install build
}

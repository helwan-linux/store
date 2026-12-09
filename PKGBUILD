# Maintainer: Saeed Badreldin <saeed@helwanlinux.org>
pkgname=hel-store
pkgver=1.1.0
pkgrel=1
pkgdesc="Software center for Helwan Linux (pacman frontend with previews and Arabic UI)"
arch=('x86_64')
url="https://github.com/helwan-linux/store"
license=('GPL3')
depends=('gtk3' 'pacman' 'polkit' 'libayatana-appindicator')
makedepends=('make' 'gcc' 'pkgconf' 'gettext')
optdepends=('pacman-contrib: accurate update notifications without root (checkupdates)'
            'libnotify: desktop notifications for updates')
backup=('etc/hel-store/protected.conf')
# NOTE: replace SKIP with the real checksum of a tagged release for reproducible builds.
source=("$pkgname-$pkgver.tar.gz::https://github.com/helwan-linux/store/archive/refs/heads/main.tar.gz")
sha256sums=('SKIP')

build() {
    cd "$srcdir/store-main/store"
    make
}

check() {
    cd "$srcdir/store-main/store"
    # GitHub/zip archives may drop the exec bit of the fake test binaries
    chmod +x tests/fake/pacman tests/fake/pkexec
    make check
}

package() {
    cd "$srcdir/store-main/store"
    make DESTDIR="$pkgdir" PREFIX=/usr install
    install -Dm644 ../LICENSE "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
}

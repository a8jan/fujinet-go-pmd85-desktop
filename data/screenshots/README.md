# Screenshots

AppStream screenshots for the software-centre listings (GNOME Software,
Flathub), and the picture at the top of the repository's README. They are
not installed with the app: the metainfo names them by absolute URL, at the
release's tag, which is what a software centre fetches:

    https://raw.githubusercontent.com/a8jan/fujinet-go-pmd85-desktop/v<version>/data/screenshots/<file>

The `v<version>` comes from `@PROJECT_VERSION@` (the metainfo is a
template), so the URLs follow each release by themselves, and resolve once
that release's tag is pushed.

## Layout

    data/screenshots/*.png   the GNOME frontend -> frontends/gnome/data/*.metainfo.xml.in

A later frontend (KDE) gets a subfolder and its own list: each frontend is
a separate AppStream component with a store page of its own.

## Conventions

* **PNG, RGB, no alpha, no metadata** (EXIF, text, colour profile chunks).
  The window shots come out RGBA but fully opaque; this converts losslessly
  and compresses as small as ImageMagick 6 gets:

      convert shot.png -strip -define png:color-type=2 -define png:bit-depth=8 \
        -define png:compression-level=9 -define png:compression-filter=4 \
        -define png:exclude-chunks=all shot.png

* **At most 1600 px wide** (Flathub scales larger ones down badly); these
  are 960 and 1150 wide, window size, unscaled.
* **Numbered by display order** (`1_...`, `2_...`). The first in the metainfo
  is `type="default"`, the store card's image.
* **A caption each** in the metainfo; it shows under the image.

## After changing them

    ctest --test-dir build -R metainfo     # offline: the markup
    appstreamcli validate --explain build/frontends/gnome/online.fujinet.go.pmd85.gnome.metainfo.xml

The second fetches every URL, so it only passes once the release's tag is
pushed; before that it reports `screenshot-image-not-found`, which is
expected.

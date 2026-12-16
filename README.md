<p align="center">
  <img src="resources/icons/library/256.png" width="112" height="112" alt="">
</p>
<h1 align="center">Library</h1>
<p align="center">A wooden bookshelf and ebook reader for KDE Plasma on Wayland.</p>

Group books into collections and drag them into reading order. New covers travel with supported EPUBs. Other formats use shelf artwork.

![The Golden Age collection on three wooden shelves](docs/images/golden-age.png)

Read EPUB, FB2, and MOBI books from the shelf or open files directly. Turn pages by dragging a corner, scrolling the mouse wheel or pressing the arrow keys.

![A page turning in Dune with the reader's white theme](docs/images/page-turn.png)

## Build on Linux

You’ll need GNU Make, CMake 3.28+, Ninja 1.11+, a C++23-capable Clang with matching `clang-scan-deps`, and OpenGL and Vulkan development files.

Bootstrap [vcpkg](https://learn.microsoft.com/en-us/vcpkg/get_started/get-started?pivots=shell-bash). Its [MuPDF overlay](ports/libmupdf) pins 1.28.7 with hyphenation and ICC color management. The build places the native `library-render` worker beside the app.

On x86-64, `make` uses `curl` to fetch the [pinned Qt kit](linux/qt.lock) into `.deps/qt/` on first use or when the pin changes. Set `QT_ROOT_DIR` to use your own matching desktop kit with Shader Tools.

```sh
export VCPKG_ROOT=/path/to/vcpkg
make run
```

`make` builds Release and Debug binaries in `bin/`. `make install` (also `make desktop`) builds Release and registers two KDE launchers in `$XDG_DATA_HOME/applications` (normally `~/.local/share/applications`). Both use the executables and icons in this checkout. Run `make install` again if you move it.

## License

Library’s original code and artwork are available under the [MIT License](LICENSE). The [wood textures](resources/wood/credits.txt), third-party dependencies, and book covers and excerpts shown in screenshots retain their respective licenses or copyrights.

The `library-render` binary links [MuPDF](https://artifex.com/licensing/). Redistribution under the AGPL requires corresponding source and license notices. Artifex also offers commercial licensing.

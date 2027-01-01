# Building llm-penpal

## Linux (Debian/Ubuntu)

```bash
sudo apt install build-essential cmake qt6-base-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build -j
./build/llm-penpal
```

To run the tests:

```bash
ctest --test-dir build --output-on-failure
```

They need neither internet nor an API key.

## Windows (with MSYS2)

Install [MSYS2](https://www.msys2.org), open its *UCRT64* terminal and run:

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,qt6-base}
cmake -S . -B build -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build -j
./build/llm-penpal
```

The tests run as on Linux.

## Windows (cross-compiled on Linux with MXE)

This produces a single `llm-penpal.exe` with Qt linked statically, so there are no
DLLs to ship. The commands are for Ubuntu 24.04.

1. Install the required packages:

   ```bash
   sudo apt install --no-install-recommends autoconf automake autopoint bison \
       build-essential cmake flex gettext git gperf intltool libgdk-pixbuf2.0-bin \
       libgl-dev libpcre2-dev libssl-dev libtool-bin libxml-parser-perl lzip \
       openssl patch perl python-is-python3 python3 python3-mako \
       python3-packaging python3-setuptools python3-yaml ruby unzip wget \
       xz-utils 7zip
   ```

2. Run the script:

   ```bash
   ./build-windows.sh
   ```

   The result is `build-win/llm-penpal.exe`.

[build-windows.sh](build-windows.sh) downloads MXE to `build-mxe`, builds the
cross-compiler and Qt with it, and then llm-penpal. The first run is slow, because
GCC and Qt are compiled from source. After that, only llm-penpal is built again.
If it stops with an error, fix the cause and run it again.

If you run out of memory, limit the number of parallel compiler processes, for
example with `JOBS=4 ./build-windows.sh`.

Do not move the project folder afterwards. MXE stores its location in many
files and would have to be built again.

### The Qt options

The list `QT_OPTIONS` in the script removes Qt features that llm-penpal does not
use and shrinks the exe. With other options, the exe can contain more libraries
than [THIRD-PARTY-LICENSES.md](THIRD-PARTY-LICENSES.md) lists.

MXE does not notice when only these options change. To build Qt again after a
change, first run
`rm build-mxe/usr/x86_64-w64-mingw32.static/installed/qt6-qtbase`.

- HTTPS uses Schannel, the TLS library built into Windows.
- Fonts are drawn by DirectWrite, which is also part of Windows, so FreeType is
  not needed. `system_harfbuzz=OFF` selects the copy of HarfBuzz in the Qt
  sources, because the one from MXE does not link without FreeType.
- Without Brotli and Zstandard, servers can compress their responses only with
  gzip or deflate.
- We were not able to configure Qt 6.12.1 without OpenGL until we also set
  `INPUT_opengl=no`.
- We also tried `timezone_locale=OFF` and `graphicsview=OFF`, but were not able to
  get Qt 6.12.1 to compile for Windows with them.

### Third-party software in the exe

The exe contains Qt and other libraries, because everything is linked
statically. [THIRD-PARTY-LICENSES.md](THIRD-PARTY-LICENSES.md) lists them with
their licenses and copyright notices.

### Testing with Wine

```bash
wine build-win/llm-penpal.exe
```

Wine older than 11.11 aborts at startup with `unimplemented function
mscms.dll.WcsCreateIccProfile`. This is a gap in Wine and does not affect
Windows. Either use a newer Wine or rename Wine's color profile:

```bash
mv ~/.wine/drive_c/windows/system32/spool/drivers/color/"srgb color space profile.icm"{,.bak}
```

Messages about `ntlm_auth` are harmless.

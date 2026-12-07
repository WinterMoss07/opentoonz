# Building on Windows

This software can be built using Visual Studio 2019 and Qt 5.x

## Required Software

### Visual Studio Community 2019
- https://www.visualstudio.microsoft.com
- During the installation, make sure to select all the Visual C++ packages.

### CMake
- https://cmake.org/download/
- CMake 3.18 or later. This will be used to create the `MSVC 2019` project file.

### Qt, Boost and the other libraries
Nothing to install: CMake downloads the prebuilt packages of
[opentoonz-thirdparty](https://github.com/WinterMoss07/opentoonz-thirdparty)
(Qt 5.15 with WinTab support, Boost headers, zlib-ng, libjpeg-turbo, libpng,
libtiff, tinyexr and FFmpeg), checks their SHA-256 and extracts them once to
`$opentoonz/thirdparty/prebuilt`. Their versions and hashes are in
`toonz/cmake/ThirdPartyPackages.cmake`.

The packages are Release builds: build OpenToonz in `Release` or
`RelWithDebInfo`.

## Acquiring the Source Code
- Note: You can also perform these next commands with Github for Desktop client.
- Clone the base repository.
- Throughout the explanation `$opentoonz` will represent the root for the base repository.

### Line endings

- Visual Studio cannot recognize UTF-8 without BOM source code properly. Furthermore, since the endline character is represented with only the LF character, one line comments in Japanese will often cause the following line to be treated as a comment by `MSVS` as well.
- In order to prevent this, please change the following setting in git so that it will preserve the proper endline characters:
- `git config core.safecrlf true`

### Using CMake to Create a Visual Studio Project
- Launch CMake
- In `Where is the source code`, navigate to `$opentoonz/toonz/sources`
- In `Where to build the binaries`, navigate to `$opentoonz/toonz/build`
- Or to wherever you usually build to.
- If the build directory is in the git repository, be sure to add the directory to .gitignore
- If the build directory is different from the one above, be sure to change to the specified directory where appropriate below.
-Click on Configure and select the version of Visual Studio you are using.
-`QT_PATH` can point to another Qt 5.15 (MSVC 2019 x64) instead of the downloaded one.
-If red lines appear in the bottom box, you can safely ignore them.
-Click Generate
-Should the CMakeLists.txt file change, such as during automatic build cleanup, there is no need to rerun CMake.

## Building
- Open `$opentoonz/toonz/build/OpenToonz.sln` and change to `Release` or `RelWithDebInfo` in the top bar.
- Compile the build.
- The output will be in the corresponding folder in `$opentoonz/toonz/build/`

## Building with Canon DSLR camera support
 You will need the Canon SDK. This requires applying for the Canon developer program and downloading the SDK.

- Copy the Header and library folders from the Canon SDK to `$opentoonz/thirdparty/canon`
  - Make sure that the library is the one from the EDSDK_64 folder.

Check the `WITH_CANON` checkbox in CMake to build with Canon DSLR camera support.

To run the program with Canon DSLR camera support, you will need to copy the .dll files from the Canon SDK into the folder where your project is built.

## Running the Program
### Setting Up the Program's Path
1. Copy the entire contents of $opentoonz/toonz/build/Release to an appropriate folder.

2. Open a Command Prompt and navigate to `$opentoonz/thirdparty/prebuilt/qt-<version>-wintab-msvc2019_64/bin`. Run the Qt program `windeployqt.exe` with the path for `OpenToonz.exe` as an argument. (Another way to do this is navigate to the exe that was created in your Release folder and drag and drop the Opentoonz.exe on top of the windeployqt.exe This will automatically generate the QT files and folders you will need.)
 - The necessary Qt library files should be in the same folder as `OpenToonz.exe`
  - These include:
    - `D3Dcompiler_**.dll`
    - `Qt5Core.dll`
    - `Qt5Gui.dll`
    - `Qt5Multimedia.dll`
    - `Qt5Network.dll`
    - `Qt5OpenGL.dll`
    - `Qt5PrintSupport.dll`
    - `Qt5Svg.dll`
    - `Qt5Widgets.dll`
    - `Qt5Xml.dll`
  - These files should be placed in the corresponding folders in the same directory as `OpenToonz.exe`:

```
.
├── OpenToonz.exe
├── audio
│   ├── qtaudio_wasapid.dll
│   └── qtaudio_windowsd.dll
├── bearer
│   └── qgenericbearerd.dll
├── iconengines
│   └── qsvgicond.dll
├── imageformats
│   ├── qgifd.dll
│   ├── qicnsd.dll
│   ├── qicod.dll
│   ├── qjpegd.dll
│   ├── qsvgd.dll
│   ├── qtgad.dll
│   ├── qtiffd.dll
│   ├── qwbmpd.dll
│   └── qwebpd.dll
├── mediaservice
│   ├── dsengined.dll
│   ├── qtmedia_audioengined.dll
│   └── wmfengined.dll
├── platforms
│   └── qwindowsd.dll
├── playlistformats
│   └── qtmultimedia_m3ud.dll
├── printsupport
│   └── windowsprintersupportd.dll
└── styles
    └── qwindowsvistastyled.dll
```

3. Copy the `bin` folder of `$opentoonz/thirdparty/prebuilt/ffmpeg-<version>-win64` as an `ffmpeg` folder next to `OpenToonz.exe` (without the `.lib` files): OpenToonz uses it to import and export videos.

### Creating the stuff Folder
If a previous binary of OpenToonz was already installed, this step and the following about creating a registry key has already been dealt with.  So feel free to skip these parts.

1. Copy the files from `$opentoonz/stuff` to an appropriate folder.

### Creating Registry Keys
1. Using the registry editor, create the following key and copy the path of the `$opentoonz/stuff` folder from above to it.
  - HKEY_LOCAL_MACHINE\SOFTWARE\OpenToonz\OpenToonz\TOONZROOT

### Running
`OpenToonz.exe` can now be run.  Congratulations!

## Debugging
1. In the Solution Explorer, select the OpenToonz project within the OpenToonz solution.
2. In the Project menu, choose Set as StartUp Project.

## Creating Translation Files
Qt translation files are generated first from the source code to .ts files, then from .ts files to a .qm file.  These files can be created in Visual Studio if the `translation_` project and `Build translation_??? only` (`translation_???`のみをビルド」) is used.  These files are not created in the default `Build Project Solution`.

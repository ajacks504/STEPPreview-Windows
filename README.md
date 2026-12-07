# STEPPreview for Windows

Native Windows 11 x64 File Explorer thumbnails and an experimental interactive Preview Pane for `.step` and `.stp` CAD files. The inherited Qt desktop viewer is available as an optional build.

![Selecting, orbiting, panning, and zooming a STEP assembly in Windows 11 File Explorer](docs/images/steppreview-demo.gif)

[View the still screenshot](docs/images/steppreview-explorer.png).

The default build produces `StepThumb.dll`, a native `IInitializeWithStream` / `IThumbnailProvider` COM server, and `StepThumbWorker.exe`. The provider passes STEP bytes and receives premultiplied BGRA pixels through an unnamed shared mapping. The worker uses Open CASCADE and a CPU rasterizer. Each request has a 64 MiB input limit and renders at up to 512 × 512 pixels. Windows places the worker in a job with a 1 GiB memory limit and terminates it if it exceeds the eight-second worker deadline. Reading the incoming Explorer stream happens before that deadline starts.

## Install from a release

Download the x64 ZIP from [Releases](../../releases), extract it into a permanent folder, and follow its included README. The setup script fetches Open CASCADE from its publisher.

## Build

Use Windows 11 x64 with Visual Studio 2022 Build Tools, the **Desktop development with C++** workload, and a Windows SDK. On a managed PC, ask IT for the MSVC v143 x64/x86 build tools and a Windows 11 SDK. VS Code and Visual C++ Redistributables are useful for editing and running programs respectively. The compiler and SDK come from the Build Tools workload.

From PowerShell in the repository:

```powershell
# Optional if CMake and Ninja are bundled with Visual Studio or already on PATH.
python -m pip install --target deps/build-tools cmake ninja
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/setup-deps.ps1 -ThumbnailOnly
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build.ps1
```

The bootstrap downloads the pinned OCCT 8.0.1 x64 release into the ignored `deps` directory. The prebuilt OCCT SDK includes more components than the thumbnailer uses. The default build stages the worker's OCCT runtime subset and preserves the bundled DLL imports required by that binary distribution. Qt, the desktop viewer, and Inno Setup are outside the default thumbnail build.

To build the optional upstream desktop viewer, run the dependency setup with `-NoInstaller` in place of `-ThumbnailOnly`, then build with `-Viewer`. The inherited packaging scripts target the upstream viewer. Use the registration procedure below for STEPPreview.

## Test

```powershell
ctest --test-dir build --output-on-failure
```

If CTest is outside PATH and CMake was installed in the workspace, use `& .\deps\build-tools\cmake\data\bin\ctest.exe --test-dir build --output-on-failure`. The thumbnail tests construct the provider through its COM class factory, check for geometry on a transparent 128 × 128 bitmap, and check that malformed STEP files fail cleanly. The preview test constructs the preview handler and checks that the worker returns a mesh with finite coordinates for the sample assembly and rejects malformed input. The Windows GitHub Actions workflow runs the same build and tests.

## Install for the current user

From a normal **64-bit** PowerShell, build first and copy the entire contents of `build\out` to a stable local folder. Keep the DLL, its sibling worker, and the runtime DLLs together. In that folder, run:

```powershell
$dll = (Resolve-Path .\StepThumb.dll).Path
& "$env:SystemRoot\System32\regsvr32.exe" $dll
```

Registration adds a STEPPreview-specific COM class and the two per-user `SystemFileAssociations` thumbnail bindings. The user's default CAD app and double-click behavior are preserved. Registration refuses to replace an existing handler in those slots. A CAD app with a higher-priority handler on its own file type may take precedence in Explorer.

Open a folder with fresh copies of the sample files and choose **Large icons**. Verify both extensions, a corrupt file, and that double-click still opens the same CAD app. Repeat after uninstall using new file copies to avoid the Explorer thumbnail cache. These Explorer checks exercise Windows' thumbnail surrogate and were not covered by the direct COM tests.

### Try the interactive Preview Pane

From the new package folder, enable the preview handler separately in normal 64-bit PowerShell:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\register-preview.ps1
```

Enable **View → Show → Preview pane** in File Explorer and select a local STEP file. Left-drag to orbit, right-drag, middle-drag, or Shift + left-drag to pan, and use the mouse wheel to zoom. Click **Fit** to restore the initial framing. The worker imports and tessellates the file once per selection. The embedded OpenGL viewport reuses that mesh while you move the camera.

Try both extensions, switching quickly between files, resizing the pane, and a malformed file. Check that folder thumbnails and your usual double-click app still work. The preview supports models within the worker limits and requires a working OpenGL context in the Explorer preview host.

Remove just the Preview Pane integration with:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\register-preview.ps1 -Uninstall
```

## Uninstall thumbnails

In the same installation folder, use the 64-bit tool again:

```powershell
$dll = (Resolve-Path .\StepThumb.dll).Path
& "$env:SystemRoot\System32\regsvr32.exe" /u $dll
```

After the success message, delete the copied installation folder. If Windows still has the DLL open, close windows displaying STEP thumbnails and retry after signing out and back in.

## Source and licenses

Based on [kartikddoshi/step-viewer](https://github.com/kartikddoshi/step-viewer) at `4fc7ed3`. The [MIT license](LICENSE) covers the upstream source. OCCT is LGPL 2.1 with the OCCT exception. See [third-party notices](THIRD_PARTY_NOTICES.md) and the licenses shipped with the [OCCT release](https://github.com/Open-Cascade-SAS/OCCT/releases/tag/V8.0.1) before redistributing binaries.

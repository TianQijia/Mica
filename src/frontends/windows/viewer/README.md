# Mica Viewer for Windows

The Windows desktop client links the shared [viewer API](../../../../docs/MICA-VIEWER.md)
at the initial baseline `9ac3a81f265e4822e2cc8929ad1ed6c1c588c651`.
Its [design reference](https://github.com/TianQijia/Mica/tree/7382d5db32583b74d38607d55a8d01cb2a6c9fbe/docs/design/mica-ui-v2)
uses DIP units. Windows keeps its system caption and native window commands.

## Build

Follow [Windows prerequisites](../../../../docs/WINDOWS.md) and run from the source root.

```powershell
python scripts/build-windows.py --arch x64
python scripts/build-windows.py --arch x64 --cuda --viewer
& 'build/windows-x64/bin/Mica Viewer.exe'
& 'build/cuda-x64/bin/Mica Viewer.exe' --backend cuda -- 'C:\Images\example.gsa'
```

CMake target `mica_viewer_gui` requires `MICA_BUILD_TOOLS=ON` and
`MICA_BUILD_VIEWER=ON`. The CUDA configuration adds the same embedded
kernels as the CLI. Keep earlier Mica Studio and Mica Archive executables
beside the viewer if opening SHC and SHPACK files through their original
Windows applications. The unified CLI also reads those formats.

## Use

Drag a GSA or GSC onto the window or use Ctrl+O. Drag images into the image
queue or add files and folders to a new archive. Use the ellipsis menu
to switch tasks and choose resource settings. Input files remain unchanged.

| Action | Shortcut |
| --- | --- |
| New archive or image queue | Ctrl+N or Ctrl+E |
| Move focus, open folder | Arrow keys, Enter |
| Check a row, select visible entries | Insert, Ctrl+A |
| Filter current folder | Ctrl+F |
| Show a preview, return | Space, Esc |
| Previous/next picture, zoom | Left/right, mouse wheel or +/− |
| Fit image, physical pixel size | 0, 1 |
| Verify selection or entire document | F5 |
| File information | Ctrl+I |
| Primary action | Ctrl+S |
| Close document | Ctrl+W |

An empty selection explicitly displays **全部提取**. Checked roots persist across
folders and filters. Review or clear them in the footer. GSA export restores
relative paths under a new directory. GSC export restores the original or
a PNG for a pixel-only frame. The active image and queue selection are
independent of the set being encoded.

Opening a GSC reads its fixed header. Each subsequent preview, verification
or export checks the file identity, size, write time and declared header
under a read share. Reopen a file after replacing it. A GSA operation checks
the index digest captured on open. These checks keep the document selection
bound to its source. Only a successful content check verifies the data.

`--archive` and `--images` preload input paths in a new task. `--output PATH`
preselects a new destination for the next save. Creating output still requires
a user action. Use a new directory for archive extraction or multiple images
and a new file for other operations. Put options before `--`.

## Validation

```powershell
python scripts/build-windows.py --arch x64 --cuda --viewer --test
ctest --test-dir build/cuda-x64 -R '^windows_viewer_' --output-on-failure
python -B -X utf8 tests/windows/viewer/test_window.py 'build/cuda-x64/bin/Mica Viewer.exe' --backend cuda --cycles 64 --output build/window-test
```

The window harness uses an isolated Win32 desktop and sends messages to its
own processes. It needs the sibling CLI binaries and Pillow. It saves actual
window captures, task events, working sets and per-operation device peaks.
The native surface test exercises WIC memory streams, EXIF, alpha and limits.

The UI samples the latest C++ progress event at most once per 33 ms timer
tick. Only the engine determines completion and publication. Previews have
a 256 MiB default budget for input and display buffers. Switching selection,
cancelling, failing to decode, closing a document, a low-memory notification
or two minutes of inactivity releases the active surface. The worker discards
stale results and keeps at most one queued replacement. There is no preview
file or retained image cache. WIC displays the first frame of multi-frame
sources. An unsupported system image decoder does not prevent exporting
a recoverable original.
Changing the preview budget invalidates any decode in flight. A device
operation already submitted can continue until its next cancellation point.

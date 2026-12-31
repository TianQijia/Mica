"""Exercise both shipping GUIs on an isolated, never-activated Win32 desktop.

Only messages to windows owned by the process we just started are allowed.
No mouse/keyboard injection, foreground changes or UI automation packages.
Append --gpu after the Studio path, Archive path and scratch directory to
also encode and verify through every hardware adapter in the GUI.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import uuid

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts/benchmarks"))
from menu_scores import load as load_scores


user = c.WinDLL("user32", use_last_error=True)
kernel = c.WinDLL("kernel32", use_last_error=True)


def api(dll, name, result, *args):
    fn = getattr(dll, name)
    fn.restype, fn.argtypes = result, args
    return fn


class Startup(c.Structure):
    _fields_ = [("size", w.DWORD), ("reserved", w.LPWSTR), ("desktop", w.LPWSTR),
                ("title", w.LPWSTR), ("options", w.DWORD * 8), ("show", w.WORD),
                ("reserved2", w.WORD), ("ptr", w.LPVOID), ("streams", w.HANDLE * 3)]


class Process(c.Structure):
    _fields_ = [("process", w.HANDLE), ("thread", w.HANDLE), ("pid", w.DWORD), ("tid", w.DWORD)]


create = api(kernel, "CreateProcessW", w.BOOL, w.LPCWSTR, w.LPWSTR, w.LPVOID, w.LPVOID, w.BOOL,
             w.DWORD, w.LPVOID, w.LPCWSTR, c.POINTER(Startup), c.POINTER(Process))
close = api(kernel, "CloseHandle", w.BOOL, w.HANDLE)
wait = api(kernel, "WaitForSingleObject", w.DWORD, w.HANDLE, w.DWORD)
terminate = api(kernel, "TerminateProcess", w.BOOL, w.HANDLE, w.UINT)
create_desktop = api(user, "CreateDesktopW", w.HANDLE, w.LPCWSTR, w.LPCWSTR, w.LPVOID, w.DWORD, w.DWORD, w.LPVOID)
close_desktop = api(user, "CloseDesktop", w.BOOL, w.HANDLE)
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
top_windows = api(user, "EnumDesktopWindows", w.BOOL, w.HANDLE, callback, w.LPARAM)
children = api(user, "EnumChildWindows", w.BOOL, w.HWND, callback, w.LPARAM)
process_id = api(user, "GetWindowThreadProcessId", w.DWORD, w.HWND, c.POINTER(w.DWORD))
class_name = api(user, "GetClassNameW", c.c_int, w.HWND, w.LPWSTR, c.c_int)
control_id = api(user, "GetDlgCtrlID", c.c_int, w.HWND)
visible = api(user, "IsWindowVisible", w.BOOL, w.HWND)
enabled = api(user, "IsWindowEnabled", w.BOOL, w.HWND)
child = api(user, "GetDlgItem", w.HWND, w.HWND, c.c_int)
position = api(user, "SetWindowPos", w.BOOL, w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT)
bounds = api(user, "GetWindowRect", w.BOOL, w.HWND, c.POINTER(w.RECT))
dpi_of = api(user, "GetDpiForWindow", w.UINT, w.HWND)
post = api(user, "PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
send = api(user, "SendMessageTimeoutW", w.LPARAM, w.HWND, w.UINT, w.WPARAM, w.LPARAM, w.UINT, w.UINT, c.POINTER(w.LPARAM))


def require(ok):
    if not ok:
        raise c.WinError(c.get_last_error())


def message(hwnd, code, wp=0, lp=0):
    out = w.LPARAM()
    require(send(hwnd, code, wp, lp, 2, 5000, c.byref(out)))
    return out.value


def text(hwnd):
    result = c.create_unicode_buffer(4096)
    message(hwnd, 0xD, len(result), c.addressof(result))  # WM_GETTEXT
    return result.value


def change(hwnd, value):
    buf = c.create_unicode_buffer(str(value))
    message(hwnd, 0xC, 0, c.addressof(buf))  # WM_SETTEXT
    assert text(hwnd) == str(value)


class App:
    def __init__(self, exe, *inputs):
        self.proc, self.hwnd = Process(), None
        startup = Startup(size=c.sizeof(Startup), desktop=desktop_name)
        cmd = c.create_unicode_buffer(subprocess.list2cmdline([str(exe), *map(str, inputs)]))
        require(create(str(exe), cmd, None, None, False, 0, None, None, c.byref(startup), c.byref(self.proc)))
        close(self.proc.thread)

    def windows(self, kind, root=None):
        found = []

        @callback
        def visit(hwnd, _):
            pid = w.DWORD()
            process_id(hwnd, c.byref(pid))
            name = c.create_unicode_buffer(80)
            if pid.value == self.proc.pid and visible(hwnd):
                class_name(hwnd, name, len(name))
                if name.value == kind:
                    found.append(hwnd)
            return True

        if root:
            children(root, visit, 0)
        else:
            top_windows(desktop, visit, 0)
        return found

    def until(self, predicate, reason):
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            if wait(self.proc.process, 0) == 0:
                raise AssertionError("GUI exited during " + reason)
            if ok := predicate():
                return ok
            time.sleep(.04)
        raise AssertionError("Timed out during " + reason)

    def __enter__(self):
        try:
            self.hwnd = self.until(lambda: self.windows("MicaWindow"), "startup")[0]
            return self
        except BaseException:
            self.__exit__(True)
            raise

    def __exit__(self, error, *_):
        if self.hwnd:
            post(self.hwnd, 0x10, 0, 0)  # WM_CLOSE
        forced = wait(self.proc.process, 3000)
        if forced:
            terminate(self.proc.process, 1)
            wait(self.proc.process, 3000)
        close(self.proc.process)
        if not error:
            assert not forced, "GUI did not close normally"

    def item(self, ident):
        return child(self.hwnd, ident)

    def ready(self, ident):
        return visible(self.item(ident)) and enabled(self.item(ident))

    def click(self, ident):
        assert self.ready(ident), f"unavailable control {ident}"
        message(self.hwnd, 0x111, ident, self.item(ident))  # WM_COMMAND

    def choose(self, ident, index):
        assert self.ready(ident)
        assert message(self.item(ident), 0x14E, index) == index  # CB_SETCURSEL
        message(self.hwnd, 0x111, 0x10000 | ident, self.item(ident))  # CBN_SELCHANGE

    def dialog(self, ident, folder=None, cancel=False):
        assert self.ready(ident)
        require(post(self.hwnd, 0x111, ident, self.item(ident)))
        dlg = self.until(lambda: self.windows("#32770"), "file picker")[0]
        ok = self.until(lambda: child(dlg, 1), "OK button")
        if folder:
            # The first confirmation can navigate into the directory. Only
            # confirm again once the picker displays our unique directory.
            edit = self.until(lambda: next((i for i in self.windows("Edit", dlg)
                                            if control_id(i) == 1152), None), "folder edit")
            change(edit, folder)
            require(post(dlg, 0x111, 1, ok))
            self.until(lambda: not visible(dlg) or text(edit) == folder.name, "folder selection")
            if visible(dlg):
                require(post(dlg, 0x111, 1, ok))
        else:
            # Accept the exact filename suggested by the app, or cancel.
            button = self.until(lambda: child(dlg, 2), "Cancel button") if cancel else ok
            require(post(dlg, 0x111, 2 if cancel else 1, button))
        self.until(lambda: not visible(dlg) and enabled(self.hwnd), "dismiss picker")

    def resize(self, ids, combos=()):
        # Simulate a 150% 1366x768 and a 200% 1920x1080 work area, with
        # room for the taskbar, without changing any system display settings.
        original = dpi_of(self.hwnd)
        dropped = {}
        for dpi, x, y in [(96, 680, 320), (144, 1366, 696), (192, 1920, 984), (original, 1120, 810)]:
            suggested = w.RECT(0, 0, x, y)
            message(self.hwnd, 0x02E0, dpi | (dpi << 16), c.addressof(suggested))  # WM_DPICHANGED
            require(position(self.hwnd, None, 0, 0, x, y, 0x16))
            message(self.hwnd, 0xF)  # WM_PAINT
            for cid in combos:
                dropped.setdefault(cid, {})[dpi] = message(self.item(cid), 0x015F)  # CB_GETDROPPEDWIDTH
            area = w.RECT()
            require(bounds(self.hwnd, c.byref(area)))
            boxes = {}
            for ident in ids:
                box = w.RECT()
                assert visible(self.item(ident)), ident
                require(bounds(self.item(ident), c.byref(box)))
                assert area.left <= box.left < box.right <= area.right, ident
                assert area.top <= box.top < box.bottom <= area.bottom, ident
                for other, a in boxes.items():
                    assert (box.right <= a.left or a.right <= box.left or
                            box.bottom <= a.top or a.bottom <= box.top), (dpi, ident, other)
                boxes[ident] = box
        for cid, widths in dropped.items():
            assert widths[192] > widths[96], (cid, widths)

    def details(self):
        require(post(self.hwnd, 0x111, 4001, self.item(4001)))
        dlg = self.until(lambda: self.windows("#32770"), "operation details")[0]
        report = self.until(lambda: "\n".join(text(i) for i in self.windows("Static", dlg)).strip(),
                            "operation report")
        require(post(dlg, 0x10, 0, 0))
        self.until(lambda: not visible(dlg), "closing details")
        return report


def menu_rows(ui, ident, has_gpu):
    # Both applications expose the scores to keyboard and screen-reader users.
    picker = ui.item(ident)
    count = message(picker, 0x146)  # CB_GETCOUNT
    assert count == (26 if has_gpu else 21)
    assert message(picker, 0x147) == 0  # CB_GETCURSEL
    rows = []
    for index in range(count):
        ui.choose(ident, index)
        label = text(picker)
        assert all(col in label for col in ("省空间", "压缩速度", "打开速度")), label
        if ident == 110:
            assert bool(ui.ready(111)) == ("GPU" in label), label
        else:
            assert bool(ui.ready(207)) == has_gpu
        rows.append(label)
    assert rows[0].startswith("自动选优") and rows[0].count("—") == 3 and "◆" not in rows[0]
    # Recompute from the local Windows measurements. In particular, unmeasured
    # modes must never inherit the Mac score or display a zero as a real score.
    full, sample = load_scores("windows")
    order = ("speed fusion dict hue vivid turbo archive metalfit jxl1 jxl jxl7 webp "
             "quick quality light chroma pro fitted prism dense context fastmetal fastcpu metal cpu").split()
    hardware = {"metal", "fastmetal", "metalfit", "vivid", "hue"}
    keys = [key for key in order if has_gpu or key not in hardware]
    for key, row in zip(keys, rows[1:], strict=True):
        record = full.get(key) or sample.get(key)
        values = record["scores"] if record else ["—"]*3
        assert ("GPU" in row) == (key in hardware), row
        assert ("◆" in row) == full.get(key, {}).get("front", False), row
        assert ("* 13" in row) == (key in sample and key not in full), row
        assert f"省空间 {values[0]}  压缩速度 {values[1]}  打开速度 {values[2]}" in row, row
    ui.choose(ident, 0)
    return rows


def choose_mgd(ui, ident):
    for index in range(message(ui.item(ident), 0x146)):
        ui.choose(ident, index)
        if "MGD1" in text(ui.item(ident)):
            return
    raise AssertionError("missing MGD1 on GPU device")


def studio_scores(ui):
    has_gpu = message(ui.item(111), 0x146) > 2
    picker = ui.item(110)
    rows = menu_rows(ui, 110, has_gpu)
    if has_gpu:
        for mode in ("PYF1", "PYM1"):
            ui.choose(110, next(i for i, label in enumerate(rows) if mode in label and "GPU" in label))
            ui.choose(111, message(ui.item(111), 0x146) - 1)
            assert mode in text(picker) and "CPU" in text(picker)
    ui.choose(110, 0)
    return rows


def studio_test(exe, source, image):
    compressed = source.with_suffix(".shc")
    restored = source.with_name(source.stem + "-还原.png")
    neighbour = source.with_name("2.png")
    image.save(neighbour)
    with App(exe, source.as_posix()) as ui:
        ui.until(lambda: ui.ready(112), "image preview")
        ui.resize([101, 102, 103, 106, 107, 108, 109, 110, 111, 112, 4001], combos=(110, 111))
        rows = studio_scores(ui)
        direction = 102 if ui.ready(102) else 103
        ui.click(direction)
        ui.until(lambda: ui.ready(112) and neighbour.name in text(ui.hwnd), "sibling image")
        ui.click(103 if direction == 102 else 102)
        ui.until(lambda: ui.ready(112) and source.name in text(ui.hwnd), "previous image")
        ui.click(107)
        ui.click(108)
        ui.click(109)
        if message(ui.item(111), 0x146) > 2:  # CB_GETCOUNT
            choose_mgd(ui, 110)
            ui.choose(111, 1)
            assert "GPU" in text(ui.item(110))
            ui.choose(111, message(ui.item(111), 0x146) - 1)
            assert "自动选优" in text(ui.item(110)) and not enabled(ui.item(111))
        ui.dialog(112, cancel=True)
        assert not compressed.exists()
        ui.dialog(112)
        ui.until(lambda: ui.ready(105) and compressed.exists(), "SHC encode")
        ui.click(105)
        ui.until(lambda: ui.ready(104) and ui.ready(112), "SHC preview")
        ui.click(104)
        ui.until(lambda: ui.ready(4001) and ui.ready(112), "SHC verification")
        ui.dialog(112)
        ui.until(lambda: ui.ready(4002) and restored.exists(), "PNG output")
        with Image.open(restored) as decoded:
            assert decoded.size == image.size and decoded.tobytes() == image.tobytes()
    broken = source.with_name("损坏.shc")
    broken.write_bytes(compressed.read_bytes()[:-1])
    with App(exe, broken) as ui:
        ui.until(lambda: ui.ready(4001), "broken SHC error")
        assert not ui.ready(112)
    print("PASS Studio preview, resizing, controls, cancellation, SHC, RGBA and damaged input")
    return rows


def archive_devices(ui, rows):
    cpu = message(ui.item(207), 0x146) - 1  # CB_GETCOUNT, last entry is CPU
    has_gpu = cpu > 1
    assert message(ui.item(204), 0x146) == 3 and "智能均衡" in text(ui.item(204))
    assert menu_rows(ui, 206, has_gpu) == rows
    assert ui.ready(206) and not visible(ui.item(205))
    ui.choose(206, next(i for i, row in enumerate(rows) if "TUR1" in row))
    assert "TUR1" in text(ui.item(206)) and "CPU" in text(ui.item(206))
    if has_gpu:
        ui.choose(207, 1)
        assert "CPU" in text(ui.item(206)) and ui.ready(208)
        choose_mgd(ui, 206)
        assert "GPU" in text(ui.item(206))
    selection = text(ui.item(206)), text(ui.item(207))
    ui.choose(204, 0)  # Fast skips the pixel codec, only Zstd can use a GPU.
    assert not visible(ui.item(206)) and not visible(ui.item(207))
    assert bool(ui.ready(208)) == has_gpu
    if has_gpu:
        message(ui.item(208), 0xF5)  # BM_CLICK toggles Zstd and sends BN_CLICKED
        assert ui.ready(207) and text(ui.item(207)) == selection[1]
        message(ui.item(208), 0xF5)
        assert not visible(ui.item(207))
    ui.choose(204, 1)
    assert selection == (text(ui.item(206)), text(ui.item(207)))
    if has_gpu:
        ui.choose(207, cpu)
        assert "GPU" not in text(ui.item(206)) and not enabled(ui.item(208))
        ui.choose(204, 0)
        assert ui.ready(208)
        message(ui.item(208), 0xF5)
        assert ui.ready(207) and "CPU" not in text(ui.item(207))
        ui.choose(207, cpu)
        assert not visible(ui.item(207)) and not message(ui.item(208), 0xF0)  # BM_GETCHECK
        ui.choose(204, 1)
    ui.choose(206, 0)


def archive_test(exe, folder, rows):
    packed = folder.with_suffix(".shpack")
    target = folder.parent / ("目标 " + uuid.uuid4().hex)
    target.mkdir()
    partial = target.parent / ("选中 " + uuid.uuid4().hex)
    partial.mkdir()
    # Trailing backslash, case-only duplicate and empty CLI argument must normalize cleanly.
    with App(exe, str(folder) + "\\", str(folder).lower() + "\\", "") as ui:
        ui.until(lambda: ui.ready(215), "input selection")
        assert message(ui.item(212), 0x1004) == 1  # LVM_GETITEMCOUNT
        archive_devices(ui, rows)
        ui.choose(204, 2)
        assert "极致压图" in text(ui.item(204))
        for bad_budget in ("0", "60 ", "60s"):
            change(ui.item(205), bad_budget)
            ui.click(215)
            assert not packed.exists() and ui.ready(4001), bad_budget
        ui.choose(204, 1)
        assert ui.ready(216) and message(ui.item(216), 0x146) == 9
        ui.choose(216, 2)
        assert ui.ready(217)
        message(ui.item(217), 0xF5)
        assert message(ui.item(217), 0xF0) and "CPU" in text(ui.item(207))
        ui.dialog(215)
        ui.until(lambda: ui.ready(213) and packed.exists(), "archive creation")
        ui.choose(204, 2)
        ui.resize([201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 212, 213, 214, 215, 216],
                  combos=(204, 206, 207, 216))
        ui.choose(204, 1)
        ui.click(213)
        ui.until(lambda: ui.ready(4001) and ui.ready(213), "archive verification")
        ui.dialog(214)
        optimized = folder.parent / (folder.name + "-优化.shpack")
        ui.until(lambda: ui.ready(213) and optimized.exists(), "archive optimization")
        assert optimized.stat().st_size <= packed.stat().st_size
    with App(exe, packed) as ui:
        ui.until(lambda: ui.ready(213), "archive inspection")
        assert message(ui.item(212), 0x1004) == len(list(folder.iterdir()))  # LVM_GETITEMCOUNT
        change(ui.item(209), "资料.txt")
        assert message(ui.item(212), 0x1004) == 1
        message(ui.item(212), 0x100, 0x24)  # VK_HOME selects the first matching item
        ui.dialog(210, folder=partial)
        one = partial / (packed.stem + "-还原")
        ui.until(lambda: one.is_dir() and ui.ready(4002) and ui.ready(215), "single entry extraction")
        assert list(one.iterdir()) == [one / "资料.txt"]
        assert (one / "资料.txt").read_bytes() == (folder / "资料.txt").read_bytes()
        change(ui.item(209), "")
        ui.dialog(215, folder=target)
        root = target / (packed.stem + "-还原")
        ui.until(lambda: root.is_dir() and ui.ready(4002) and ui.ready(215), "archive extraction")
        for f in folder.iterdir():
            if f.is_file():
                assert (root / f.name).read_bytes() == f.read_bytes()
            else:
                assert (root / f.name).is_dir()
    broken = packed.with_name("损坏.shpack")
    broken.write_bytes(packed.read_bytes()[:-1])
    with App(exe, broken) as ui:
        ui.until(lambda: ui.ready(4001), "broken archive error")
        assert not ui.ready(213) and not ui.ready(215)
    print("PASS Archive budget, creation, verification, optimization, search, partial/full extraction and damaged input")
    return rows


def long_and_surrogate_test(studio, archive, scratch, image):
    # Keep the extended prefix for Python's cleanup as well, even when the
    # host has LongPathsEnabled off. Give both apps an ordinary long path.
    base = str(scratch)
    extended = "\\\\?\\UNC\\" + base[2:] if base.startswith("\\\\") else "\\\\?\\" + base
    with tempfile.TemporaryDirectory(dir=extended) as temp:
        deep = Path(temp).joinpath(*[f"{i}" + "长" * 52 for i in range(5)])
        deep.mkdir(parents=True)
        first, second = deep / "a.png", deep / "b.png"
        image.save(first)
        image.save(second)
        plain_first = str(scratch / Path(temp).name / first.relative_to(temp))
        assert len(plain_first) > 260
        with App(studio, plain_first) as ui:
            ui.until(lambda: ui.ready(112) and (ui.ready(102) or ui.ready(103)), "long-path Studio sibling scan")
            direction = 102 if ui.ready(102) else 103
            ui.click(direction)
            ui.until(lambda: ui.ready(112) and "b.png" in text(ui.hwnd), "long-path sibling switch")
        with App(archive, plain_first) as ui:
            ui.until(lambda: ui.ready(215), "long-path Archive staging")
            assert message(ui.item(212), 0x1004) == 1
    # Unpaired UTF-16 surrogate sibling filename must not block Studio from opening a valid photo.
    surrogate_dir = scratch / "代理项测试"
    surrogate_dir.mkdir()
    valid = surrogate_dir / "ok.png"
    image.save(valid)
    create_file = api(kernel, "CreateFileW", w.HANDLE, c.c_void_p, w.DWORD, w.DWORD,
                      w.LPVOID, w.DWORD, w.DWORD, w.HANDLE)
    delete_file = api(kernel, "DeleteFileW", w.BOOL, c.c_void_p)
    raw_name = (str(surrogate_dir) + "\\bad_").encode("utf-16-le") + b"\x00\xd8" + ".txt\0".encode("utf-16-le")
    buf = c.create_string_buffer(raw_name, len(raw_name))
    h = create_file(c.addressof(buf), 0x40000000, 0, None, 2, 0x80, None)
    try:
        if h != w.HANDLE(-1).value:
            close(h)
        with App(studio, valid) as ui:
            ui.until(lambda: ui.ready(112), "preview beside unpaired UTF-16 sibling")
    finally:
        delete_file(c.addressof(buf))
    print("PASS long (>260 char) paths and unpaired UTF-16 surrogate sibling handling")


def gpu_test(studio, archive, scratch):
    source = scratch / "GPU 输入"
    source.mkdir()
    w, h = 360, 240
    pixels = bytes(v for y in range(h) for x in range(w)
                   for v in ((x + y) * 250 // (w + h), y * 250 // h, x * 250 // w))
    bmp = source / "测试图片.bmp"
    Image.frombytes("RGB", (w, h), pixels).save(bmp)
    (source / "数据块.dat").write_bytes(b"Mica Windows verification " * 92000)
    with App(studio, bmp) as ui:
        ui.until(lambda: ui.ready(112), "GPU test preview")
        # The first and last items are Auto and CPU.
        adapters = range(1, message(ui.item(111), 0x146) - 1)
        if not adapters:
            print("SKIP no hardware adapters available")
            return
        for index in adapters:
            choose_mgd(ui, 110)  # MGD1
            ui.choose(111, index)
            ui.dialog(112)
            dest = bmp.with_suffix(".shc")
            ui.until(lambda: dest.is_file() and ui.ready(105), "GPU image output")
            assert dest.read_bytes()[:4] == b"MGD1" and "GPU" in ui.details()
            subprocess.run([studio.parent / "shc.exe", "verify", dest], check=True)
            dest.rename(scratch / f"{index}.shc")
            print("PASS Studio on", text(ui.item(111)))
    for index in adapters:
        with App(archive, source) as ui:
            ui.until(lambda: ui.ready(215), "GPU archive inputs")
            choose_mgd(ui, 206)  # MGD1
            ui.choose(207, index)
            message(ui.item(208), 0xF1, 1)  # BM_SETCHECK for GPU Zstd
            ui.dialog(215)
            dest = source.with_suffix(".shpack")
            ui.until(lambda: dest.is_file() and ui.ready(213), "GPU archive output")
            report = ui.details()
            assert text(ui.item(207)) in report and "GPU 试压 2 块" in report, report
            subprocess.run([archive.parent / "shpack.exe", "verify", dest], check=True)
            dest.rename(scratch / f"{index}.shpack")
            print("PASS Archive on", text(ui.item(207)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("studio", "archive", "scratch"):
        parser.add_argument(arg, type=lambda p: Path(p).resolve())
    parser.add_argument("--gpu", action="store_true")
    args = parser.parse_args()
    desktop_name = "MicaTest" + uuid.uuid4().hex
    desktop = create_desktop(desktop_name, None, None, 0, 0x10000000, None)
    if not desktop:
        print("SKIP unable to create isolated desktop", c.get_last_error())
        sys.exit(77)
    try:
        with tempfile.TemporaryDirectory(dir=args.scratch, prefix="Mica UI 测试 ") as tmp:
            folder = Path(tmp) / "样本 甲"
            folder.mkdir()
            source = folder / "测试 图片.png"
            image = Image.frombytes("RGBA", (67, 31), bytes(i % 253 for i in range(67 * 31 * 4)))
            image.save(source)
            (folder / "资料.txt").write_text("Mica Windows", encoding="utf-8")
            (folder / "空目录").mkdir()
            rows = studio_test(args.studio, source, image)
            archive_test(args.archive, folder, rows)
            long_and_surrogate_test(args.studio, args.archive, Path(tmp), image)
            if args.gpu:
                gpu_test(args.studio, args.archive, Path(tmp))
    finally:
        close_desktop(desktop)

"""Exercise the shipping viewer on a private, never-activated Win32 desktop.

Run test_window.py "path/to/Mica Viewer.exe" --backend cpu --output DIR.
Only this test's process receives messages. PrintWindow captures its client
area directly. No input injection, desktop switching or full-screen capture.
"""
import argparse
from contextlib import contextmanager
import ctypes as c
from ctypes import wintypes as w
from hashlib import sha256
import json
from pathlib import Path
import re
import sys
import tempfile
import time
import uuid

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import test_gui as win
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "cross_platform"))
from viewer_fixtures import Native, create, encode
from test_backends import exact_tree
from test_source_exact import make_bmp

# WM_COMMAND identifiers shared with the ordinary menus and accelerators.
BACK, FORWARD, PRIMARY, VERIFY, CANCEL, PREVIEW, EXIT_PREVIEW, SEARCH = range(101, 109)
CLOSE, GALLERY, LIST, COMPACT, CLEAR, PREV, NEXT, TOGGLE, SELECT_ALL, ENTER = range(109, 119)
EXPORT, BUDGET_SMALL, BUDGET_NORMAL = 129, 154, 155
STATUS, PROGRESS, FILTER = 501, 502, 503
HOME, DOWN = 0x24, 0x28

gdi = c.WinDLL("gdi32", use_last_error=True)
psapi = c.WinDLL("psapi", use_last_error=True)
prop = win.api(win.user, "GetPropW", w.HANDLE, w.HWND, w.LPCWSTR)
client_rect = win.api(win.user, "GetClientRect", w.BOOL, w.HWND, c.POINTER(w.RECT))
print_window = win.api(win.user, "PrintWindow", w.BOOL, w.HWND, w.HDC, w.UINT)
create_dc = win.api(gdi, "CreateCompatibleDC", w.HDC, w.HDC)
delete_dc = win.api(gdi, "DeleteDC", w.BOOL, w.HDC)
select = win.api(gdi, "SelectObject", w.HGDIOBJ, w.HDC, w.HGDIOBJ)
delete = win.api(gdi, "DeleteObject", w.BOOL, w.HGDIOBJ)
flush = win.api(gdi, "GdiFlush", w.BOOL)


class BitmapInfo(c.Structure):
    _fields_ = [("size", w.DWORD), ("width", w.LONG), ("height", w.LONG),
                ("planes", w.WORD), ("bits", w.WORD), ("rest", w.DWORD * 6)]


class Counters(c.Structure):
    _fields_ = [("size", w.DWORD), ("faults", w.DWORD), ("peak", c.c_size_t),
                ("rss", c.c_size_t), ("rest", c.c_size_t * 6)]


create_bitmap = win.api(gdi, "CreateDIBSection", w.HBITMAP, w.HDC, c.POINTER(BitmapInfo),
                        w.UINT, c.POINTER(w.LPVOID), w.HANDLE, w.DWORD)
memory = win.api(psapi, "GetProcessMemoryInfo", w.BOOL, w.HANDLE, c.POINTER(Counters), w.DWORD)


@contextmanager
def isolated_desktop():
    # Reuse the CreateProcessW launcher and process-scoped enumeration in test_gui.py.
    win.desktop_name = "MicaViewerTest" + uuid.uuid4().hex
    win.desktop = win.create_desktop(win.desktop_name, None, None, 0, 0x10000000, None)
    if not win.desktop:
        print("SKIP unable to create isolated desktop", c.get_last_error())
        sys.exit(77)
    try:
        yield
    finally:
        win.require(win.close_desktop(win.desktop))


def capture(hwnd):
    rect = w.RECT()
    win.require(client_rect(hwnd, c.byref(rect)))
    width, height = rect.right, rect.bottom
    assert 0 < width <= 8192 and 0 < height <= 8192, (width, height)
    header = BitmapInfo(c.sizeof(BitmapInfo), width, -height, 1, 32)
    dc = create_dc(None)
    win.require(dc)
    pixels = w.LPVOID()
    try:
        bitmap = create_bitmap(dc, c.byref(header), 0, c.byref(pixels), None, 0)
        win.require(bitmap and pixels.value)
        previous = select(dc, bitmap)
        try:
            win.require(previous)
            for flags in (1, 3, None):  # PW_CLIENTONLY, PW_RENDERFULLCONTENT, WM_PRINTCLIENT
                if flags is None:
                    win.message(hwnd, 0x318, dc, 0xC)
                elif not print_window(hwnd, dc, flags):
                    continue
                win.require(flush())
                image = Image.frombytes("RGB", (width, height),
                                        c.string_at(pixels, width * height * 4), "raw", "BGRX")
                if any(a != b for a, b in image.getextrema()):
                    return image
            raise AssertionError("Empty PrintWindow and WM_PRINTCLIENT frames")
        finally:
            if previous:
                select(dc, previous)
            delete(bitmap)
    finally:
        delete_dc(dc)


class Viewer(win.App):
    def __init__(self, run, *args):
        self.run, self.last = run, None
        super().__init__(run.exe, "--backend", run.backend, *args)
        run.log("launch", pid=self.proc.pid, args=list(map(str, args)))

    def __enter__(self):
        try:
            self.hwnd = self.until(lambda: self.windows("MicaViewer2"), "viewer window")[0]
            self.until(lambda: self.item(STATUS) and self.item(PROGRESS), "status controls")
            self.expect("就绪", "内容未校验")
            return self
        except BaseException:
            self.__exit__(True)
            raise

    def __exit__(self, error, *_):
        if self.hwnd and win.wait(self.proc.process, 0) == 0:
            self.hwnd = None  # process exited, never post to a recycled handle
            if not error:
                win.close(self.proc.process)
                raise AssertionError("Viewer exited unexpectedly")
        if error and self.hwnd:
            try:
                self.shot("failure")
            except Exception as e:
                self.run.log("capture-error", message=str(e))
        try:
            if not error and self.hwnd:
                self.sample("before-close")
                self.command(CLOSE)
                self.expect("就绪")
                self.sample("closed-document")
        finally:
            super().__exit__(error)
            self.run.log("closed", pid=self.proc.pid)

    def own(self, hwnd):
        pid = w.DWORD()
        win.require(win.process_id(hwnd, c.byref(pid)))
        if pid.value != self.proc.pid:
            raise RuntimeError("Window ownership changed")
        return hwnd

    def command(self, ident):
        self.run.log("command", id=ident)
        win.message(self.own(self.hwnd), 0x111, ident)  # WM_COMMAND

    def key(self, vk):
        self.run.log("key", vk=vk)
        win.message(self.own(self.hwnd), 0x100, vk, 1)  # WM_KEYDOWN to this window only

    def click_dip(self, x, y):
        # Exercise the painted controls through the same Win32 hit testing
        # as a mouse click. Leave the user's pointer and focus untouched.
        hwnd = self.own(self.hwnd)
        scale = win.dpi_of(hwnd) / 96
        pos = round(y*scale) << 16 | round(x*scale)
        self.run.log("click", x=x, y=y)
        win.message(hwnd, 0x200, 0, pos)
        win.message(hwnd, 0x201, 1, pos)
        win.message(hwnd, 0x202, 0, pos)

    def sample(self, checkpoint=None):
        status = win.text(self.own(self.item(STATUS)))
        percent = win.message(self.own(self.item(PROGRESS)), 0x408)  # PBM_GETPOS
        assert 0 <= percent <= 100, ("Invalid progress", percent)
        if checkpoint or (status, percent) != self.last:
            stats = Counters(size=c.sizeof(Counters))
            win.require(memory(self.proc.process, c.byref(stats), stats.size))
            hwnd = self.own(self.hwnd)
            self.run.log("state", pid=self.proc.pid, checkpoint=checkpoint, status=status,
                         progress=percent, workingSetBytes=stats.rss, peakWorkingSetBytes=stats.peak,
                         peakDeviceBytes=prop(hwnd, "Mica.PeakDeviceBytes") or 0,
                         previewBytes=prop(hwnd, "Mica.PreviewBytes") or 0)
            self.last = status, percent
        return status, percent

    def expect(self, *terms, name="", timeout=30):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if win.wait(self.proc.process, 0) == 0:
                raise AssertionError("Viewer exited while waiting for " + repr(terms))
            status, _ = self.sample()
            if name in status and any(term in status for term in terms):
                return status
            if "失败" in status:
                raise AssertionError(status)
            time.sleep(.015)
        raise AssertionError(("Timeout", terms, name, self.last))

    def preview(self, name):
        # The engine can report “预览 98% · …” before the UI has a surface.
        self.expect("预览 · ", name=name)
        assert prop(self.own(self.hwnd), "Mica.PreviewBytes"), "Preview has no surface"

    def timed_result(self, term):
        status = self.expect(term)
        assert re.search(r"耗时 \d+\.\d 秒$", status), status
        assert "已用" not in win.text(self.own(self.item(PROGRESS)))
        time.sleep(.15)
        assert self.sample()[0] == status, "Terminal duration did not freeze"

    def compact_window(self):
        hwnd = self.own(self.hwnd)
        rect = w.RECT()
        win.require(win.bounds(hwnd, c.byref(rect)))
        dpi = win.dpi_of(hwnd)
        # Move neither the window nor the Z order. Do not activate it.
        try:
            win.require(win.position(hwnd, None, 0, 0, 605*dpi//96, 478*dpi//96, 0x16))
            self.shot("A1-narrow")
        finally:
            win.require(win.position(hwnd, None, 0, 0, rect.right-rect.left, rect.bottom-rect.top, 0x16))

    def shot(self, name):
        image = capture(self.own(self.hwnd))
        self.save_frame(name, image)
        self.sample(name)
        return image

    def save_frame(self, name, image):
        path = self.run.output / (name + ".png")
        image.save(path)
        self.run.log("capture", file=path.name, client=image.size,
                     sha256=sha256(path.read_bytes()).hexdigest())


class Run:
    def __init__(self, args):
        self.exe, self.backend, self.output = args.bin, args.backend, args.output
        self.native = Native(args.bin.parent, args.backend)
        self.mica = args.bin.with_name("mica.exe")
        self.started = time.monotonic()
        self.events = self.output / "events.jsonl"

    def log(self, event, **fields):
        record = dict(ms=round(1000 * (time.monotonic() - self.started)), event=event, **fields)
        with self.events.open("a", encoding="utf-8") as out:
            print(json.dumps(record, ensure_ascii=False), file=out)

    def cli(self, *args):
        return self.native.command(self.mica, *args)

    def summary(self):
        events = [json.loads(line) for line in self.events.read_text("utf-8").splitlines()]
        samples = [row for row in events if row["event"] == "state"]
        cycles = [row for row in samples if (row["checkpoint"] or "").startswith("cycle-")]
        released = [row for row in samples if row["checkpoint"] in
                    ("exit-preview", "closed-document", "cancelled-preview", "failed-preview",
                     "budget-failed", "source-changed", "A4-cancelled")]
        assert cycles and all(row["previewBytes"] == 257*129*4 for row in cycles), cycles
        assert all((row["peakDeviceBytes"] > 0) == (self.backend == "cuda") for row in cycles)
        assert released and all(row["previewBytes"] == 0 for row in released), released
        summary = {
            "backend": self.backend, "binary": str(self.exe), "sha256": events[0]["sha256"],
            "windows": sum(row["event"] == "launch" for row in events),
            "screenshots": [row["file"] for row in events if row["event"] == "capture"],
            "previewWorkingSetBytes": [row["workingSetBytes"] for row in cycles],
            "previewBytes": [row["previewBytes"] for row in cycles],
            "peakDeviceBytes": max(row["peakDeviceBytes"] for row in samples),
            "releaseSamples": [{k: row[k] for k in ("pid", "checkpoint", "workingSetBytes", "previewBytes")}
                               for row in released],
            "peakWorkingSetBytes": max(row["peakWorkingSetBytes"] for row in samples),
            "cancelAtPercent": next(row["progress"] for row in samples
                                    if row["checkpoint"] == "before-cancel"),
            "result": "pass",
        }
        (self.output / "summary.json").write_text(
            json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def center_sample(frame):
    # Compare rendered preview content independently of labels or button states.
    x, y = frame.width // 2, frame.height // 2
    return [frame.getpixel((x+i, y+j)) for i in range(-32, 32, 3) for j in range(-32, 32, 3)]


def archive_test(run, root, cycles):
    archive, out = root / "legacy.gsa", root / "双选结果"
    with Viewer(run, "--output", out, "--", archive) as ui:
        ui.shot("A1-root")
        rect = w.RECT()
        win.require(client_rect(ui.hwnd, c.byref(rect)))
        side = 160 if rect.right * 96 / win.dpi_of(ui.hwnd) >= 670 else 0
        ui.click_dip(side+22, 98)
        ui.expect("已选 1 项")
        ui.command(CLEAR)
        ui.compact_window()
        ui.command(VERIFY)
        ui.expect("校验通过")
        ui.key(HOME)
        ui.key(DOWN)  # docs, images, other.txt
        ui.command(ENTER)
        ui.expect("images")
        ui.command(BACK)
        ui.expect("3 项")
        ui.command(FORWARD)
        ui.expect("5 项")
        ui.command(GALLERY)
        ui.shot("A1-gallery")
        ui.command(COMPACT)
        ui.shot("A1-compact")
        ui.command(LIST)
        ui.command(SEARCH)
        box = ui.own(ui.item(FILTER))
        win.change(box, ".png")
        ui.command(SELECT_ALL)
        ui.expect("已选 2 项")
        ui.shot("A1-filter")
        win.change(box, "no such entry")
        ui.expect("已选 2 项")
        ui.shot("A1-filter-empty")
        ui.command(CLEAR)
        ui.command(SEARCH)
        ui.expect("5 项")
        ui.key(HOME)
        ui.command(PREVIEW)
        ui.preview("a.png")
        a = center_sample(ui.shot("B2-archive-a"))
        ui.command(NEXT)
        ui.preview("b.png")
        b = center_sample(ui.shot("B2-archive-b"))
        assert a != b, "Next image did not change rendered pixels"
        ui.command(PREV)
        ui.preview("a.png")
        # Submit A→B→A without waiting for B. Only A may survive the burst.
        for i in range(cycles):
            ui.command(NEXT)
            ui.command(PREV)
            ui.preview("a.png")
            ui.sample(f"cycle-{i+1}")
        assert center_sample(ui.shot("B2-latest-a")) == a, "Stale preview won"
        for name in ("b.png", "photo.jpg", "rgb.bmp", "rgb.tiff"):
            ui.command(NEXT)
            ui.preview(name)
        ui.shot("B2-tiff")
        ui.command(EXIT_PREVIEW)
        ui.sample("exit-preview")
        ui.key(HOME)
        ui.command(TOGGLE)
        ui.expect("已选 1 项")
        ui.key(DOWN)
        ui.command(TOGGLE)
        ui.expect("已选 2 项")
        ui.shot("A1-multiple")
        assert not out.exists(), "Selection or preview wrote to the export path"
        ui.command(PRIMARY)
        ui.expect("完成")
        assert exact_tree(out) == {"images": None, **{
            f"images/{n}": (root / "input/images" / n).read_bytes() for n in ("a.png", "b.png")}}
        ui.shot("A1-extracted")
    # A directory and a file exercise paths outside the shared image batch.
    out = root / "目录和单文件"
    with Viewer(run, "--output", out, "--", archive) as ui:
        ui.key(HOME)
        ui.command(TOGGLE)
        ui.key(DOWN)
        ui.key(DOWN)
        ui.command(TOGGLE)
        ui.expect("已选 2 项")
        ui.command(PRIMARY)
        ui.expect("完成")
        expected = exact_tree(root / "input")
        assert exact_tree(out) == {k: v for k, v in expected.items()
                                   if k in {"docs", "other.txt"} or k.startswith("docs/")}
    out = root / "单件结果"
    with Viewer(run, "--output", out, "--", archive) as ui:
        ui.key(HOME)
        ui.key(DOWN)
        ui.key(DOWN)
        ui.command(TOGGLE)
        ui.expect("已选 1 项")
        ui.command(PRIMARY)
        ui.expect("完成")
        assert exact_tree(out) == {"other.txt": (root / "input/other.txt").read_bytes()}
    print("PASS GSA navigation, filter, preview generation and exact selection", flush=True)


def single_test(run, root):
    source = root / "a.png.gsc"
    export = root / "导出 原件.png"
    with Viewer(run, "--output", export, "--", source) as ui:
        ui.shot("GSC-inspect")
        ui.command(VERIFY)
        ui.timed_result("校验通过")
        ui.command(PREVIEW)
        ui.preview(source.name)
        ui.shot("B2-gsc")
        assert not export.exists()
        ui.command(PRIMARY)
        ui.timed_result("完成")
        assert export.read_bytes() == (root / "input/images/a.png").read_bytes()

    # Keep all header bytes intact. An inspect may open it, verify must fail.
    damaged = root / "损坏.gsc"
    raw = bytearray(source.read_bytes())
    raw[-1] ^= 1
    damaged.write_bytes(raw)
    with Viewer(run, "--", damaged) as ui:
        ui.command(VERIFY)
        ui.expect("失败")
        assert ui.last[1] < 100
        ui.shot("GSC-corrupt")
        ui.command(CLOSE)
        ui.expect("就绪")
        ui.shot("A-home")
    with Viewer(run, "--", root / "pixels.gsc") as ui:
        ui.command(PRIMARY)
        ui.preview("pixels.gsc")
        ui.command(EXIT_PREVIEW)
        ui.expect("内容未校验")
        ui.command(VERIFY)
        ui.expect("校验通过")
    print("PASS GSC header, raster, verification, preview, exact export and corruption", flush=True)


def replaced_input_test(run, root):
    source = root / "changed.gsc"
    target = root / "wrong-original.png"
    source.write_bytes((root / "a.png.gsc").read_bytes())
    with Viewer(run, "--output", target, "--", source) as ui:
        ui.command(VERIFY)
        ui.expect("校验通过")
        ui.command(PREVIEW)
        ui.preview(source.name)
        replacement = root / "new-file.gsc"
        replacement.write_bytes((root / "pixels.gsc").read_bytes())
        replacement.replace(source)
        for action in (VERIFY, PREVIEW, EXPORT):
            ui.command(action)
            ui.expect("失败", name="重新打开")
            ui.sample("source-changed")
            assert ui.last[1] < 100 and not target.exists()
        ui.shot("B2-source-changed")
    print("PASS changed GSC source invalidates preview, verification and export", flush=True)


def writing_test(run, root):
    source, archive = root / "input", root / "新归档.gsa"
    with Viewer(run, "--archive", "--output", archive, "--", *sorted(source.iterdir())) as ui:
        ui.shot("A3-create")
        assert not archive.exists()
        ui.command(PRIMARY)
        ui.timed_result("完成")
        ui.shot("A3-saved")
    run.cli("verify", archive)
    restored = root / "archive-check"
    run.cli("unpack", archive, restored)
    assert exact_tree(restored) == exact_tree(source)

    images, dest = source / "images", root / "批量结果"
    with Viewer(run, "--images", "--output", dest, "--", *sorted(images.iterdir())) as ui:
        ui.shot("A4-queue")
        assert not dest.exists()
        ui.command(PRIMARY)
        ui.timed_result("完成")
        ui.shot("A4-saved")
    restored = root / "batch-check"
    run.cli("unpack", "--batch", dest, restored)
    assert exact_tree(restored) == exact_tree(images)
    one = root / "单图.gsc"
    with Viewer(run, "--images", "--output", one, "--", images / "a.png") as ui:
        ui.shot("C4-single")
        ui.command(PRIMARY)
        ui.timed_result("完成")
        ui.shot("C4-saved")
    restored = root / "single-check.png"
    run.cli("unpack", one, restored)
    assert restored.read_bytes() == (images / "a.png").read_bytes()
    print("PASS archive creation, image queue and single image, verified by mica", flush=True)


def cancelled_preview_test(run, root):
    a = root / "input/images/a.png"
    large, broken = root / "large.bmp", root / "broken.png"
    large.write_bytes(make_bmp(3840, 2160, 24))
    broken.write_bytes(a.read_bytes()[:12])
    with Viewer(run, "--images", "--", a, large, broken) as ui:
        ui.preview(a.name)
        ui.command(NEXT)
        assert win.visible(ui.item(PROGRESS)), "No active preview to cancel"
        ui.command(CANCEL)
        ui.expect("已取消")
        ui.sample("cancelled-preview")
        ui.command(PREV)
        ui.preview(a.name)
        ui.command(PREV)  # wrap to the malformed file
        ui.expect("失败")
        ui.sample("failed-preview")
        ui.shot("A4-broken-image")
        ui.command(NEXT)
        ui.preview(a.name)
        ui.command(NEXT)
        assert win.visible(ui.item(PROGRESS))
        # Lower the limit while the previous 256 MiB request is still in flight.
        ui.command(BUDGET_SMALL)
        ui.expect("失败", name="预算")
        ui.sample("budget-failed")
        ui.shot("A4-budget")
        ui.command(BUDGET_NORMAL)
        ui.command(PREVIEW)
        ui.preview(large.name)
        ui.command(PREV)
        ui.preview(a.name)
        for _ in range(12):
            ui.command(NEXT)
            ui.command(CANCEL)
            ui.expect("已取消")
            ui.sample("cancelled-preview")
            ui.command(PREV)
            ui.preview(a.name)
    print("PASS cancellation and decode failure release the surface, then recover", flush=True)


def cancellation_test(run, root):
    # A long queue gives the worker enough time to report actual item progress.
    source, out = root / "长队列", root / "不应发布"
    source.mkdir()
    # BMPs are independent image jobs. Unlike one shared PNG group they
    # expose completed items while the remaining images are still encoding.
    image = (root / "input/images/rgb.bmp").read_bytes()
    for i in range(256):
        (source / f"{i:03}.bmp").write_bytes(image)
    before = set(root.iterdir())
    with Viewer(run, "--images", "--output", out, "--", source) as ui:
        ui.command(PRIMARY)
        deadline = time.monotonic() + 20
        previous = -1
        while True:
            status, percent = ui.sample()
            assert time.monotonic() < deadline and "完成" not in status and "失败" not in status, ui.last
            caption = win.text(ui.own(ui.item(PROGRESS)))
            match = re.search(r"已用 (\d{2,}):([0-5]\d)\.(\d)", caption)
            assert match, caption
            minutes, seconds, tenths = map(int, match.groups())
            elapsed = 600 * minutes + 10 * seconds + tenths
            assert elapsed >= previous, caption
            previous = elapsed
            if 30 <= percent < 100:
                break
            time.sleep(.005)
        assert win.visible(ui.item(PROGRESS)), "Native progress bar hidden while encoding"
        active = capture(ui.own(ui.hwnd))
        ui.sample("before-cancel")
        ui.command(CANCEL)
        ui.save_frame("A4-progress", active)
        ui.timed_result("已取消")
        ui.shot("A4-cancelled")
        assert ui.last[1] < 100 and not out.exists()
    assert set(root.iterdir()) == before, "Cancelled batch left staging files"
    print("PASS real in-flight progress, cancel and no publication", flush=True)


def exercise(run, root, cycles):
    run.log("start", executable=str(run.exe), backend=run.backend, cycles=cycles,
            sha256=sha256(run.exe.read_bytes()).hexdigest(), devices=run.native.selected_devices())
    create(root)
    encode(root, run.native)
    with isolated_desktop():
        archive_test(run, root, cycles)
        single_test(run, root)
        replaced_input_test(run, root)
        writing_test(run, root)
        cancelled_preview_test(run, root)
        cancellation_test(run, root)
    assert not list(root.rglob(".shpack.*")), "Leaked staging directory"
    run.summary()
    run.log("pass")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bin", type=lambda p: Path(p).resolve(strict=True))
    parser.add_argument("--backend", choices=("cpu", "cuda"), default="cpu")
    parser.add_argument("--output", type=Path, help="retain screenshots and JSONL samples")
    parser.add_argument("--cycles", type=int, default=6, help="rapid next/previous pairs")
    args = parser.parse_args()
    if args.cycles < 1 or not __debug__:
        parser.error("Use at least one cycle and enable Python assertions")
    # Make GetClientRect and the captured DIB agree on high-DPI monitors.
    dpi = win.api(win.user, "SetThreadDpiAwarenessContext", w.HANDLE, w.HANDLE)
    win.require(dpi(-4))  # PER_MONITOR_AWARE_V2, local to the test thread
    with tempfile.TemporaryDirectory(prefix="Mica Viewer 测试 ") as folder:
        root = Path(folder)
        args.output = args.output.resolve() if args.output else root / "evidence"
        args.output.mkdir(parents=True, exist_ok=True)
        if (args.output / "events.jsonl").exists():
            args.output = Path(tempfile.mkdtemp(prefix=args.backend + "-", dir=args.output))
        print("Viewer evidence", args.output, flush=True)
        run = Run(args)
        try:
            exercise(run, root / "输入集", args.cycles)
        except Exception as error:
            run.log("failed", reason=str(error))
            raise
    print("PASS isolated Windows viewer", args.backend)


if __name__ == "__main__":
    main()

"""Drive the actual editor and real player on private game copies using native window messages."""
import ctypes as c
from ctypes import wintypes as wt
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time

exe = Path(sys.argv[1]).resolve()
source = Path(__file__).resolve().parents[1]
ui = c.WinDLL("user32")
ui.SetProcessDpiAwarenessContext(c.c_void_p(-4))
ui.FindWindowExW.argtypes = [wt.HWND, wt.HWND, wt.LPCWSTR, wt.LPCWSTR]
ui.FindWindowExW.restype = wt.HWND
ui.GetWindowThreadProcessId.argtypes = [wt.HWND, c.POINTER(wt.DWORD)]
ui.SendMessageTimeoutW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM, wt.UINT, wt.UINT,
                                  c.POINTER(c.c_size_t)]
ui.GetClientRect.argtypes = [wt.HWND, c.POINTER(wt.RECT)]


def send(hwnd, msg, w=0, l=0):
    result = c.c_size_t()
    assert hwnd and ui.SendMessageTimeoutW(hwnd, msg, w, l, 2, 8000, c.byref(result)), (hwnd, msg, w)
    return result.value


def wait_for(predicate):
    until = time.monotonic() + 15
    while time.monotonic() < until:
        result = predicate()
        if result:
            return result
        time.sleep(0.06)
    raise AssertionError(f"Timed out waiting for {predicate.__name__}")


def find_editor(process):
    hwnd = None
    while hwnd := ui.FindWindowExW(None, hwnd, "StandaloneLevelEditor", None):
        pid = wt.DWORD()
        ui.GetWindowThreadProcessId(hwnd, c.byref(pid))
        if pid.value == process.pid:
            return hwnd


def text(hwnd):
    buf = c.create_unicode_buffer(8192)
    send(hwnd, 13, len(buf), c.addressof(buf))
    return buf.value


def run_editor(folder):
    scene = folder / "room.json"
    initial = {"camera": {"position": [0, 0, 0]}, "waypoints": [[0, -2, 0], [0, 2, 0]],
               "custom": {"keep": True}}
    scene.write_text(json.dumps(initial))
    manifest = folder / "game.json"
    manifest.write_text(json.dumps(dict(scene="room.json", name="Editor acceptance", script="main.lua")))
    saved_manifest = manifest.read_bytes()
    shutil.copyfile(source / "tests/assets/triangle.glb", folder / "triangle.glb")
    (folder / "main.lua").write_text("""
function OnStart()
    assert(World.find('triangle') and World.find('Box') and World.find('Trigger 7'))
    print('EDITOR_PREVIEW_OK')
    Game.quit()
end
""")
    process = subprocess.Popen([exe, "--game", folder, "--scene", "room.json"])
    try:
        main = wait_for(lambda: find_editor(process))
        viewport = wait_for(lambda: ui.FindWindowExW(main, None, "StandaloneEngineEditorViewport", None))
        log = wait_for(lambda: ui.FindWindowExW(main, None, "EDIT", None))
        wait_for(lambda: "Scene loaded" in text(log))
        command = lambda value: send(main, 0x111, value)
        rect = wt.RECT()
        ui.GetClientRect(viewport, c.byref(rect))
        w, h = rect.right, rect.bottom

        def mouse(msg, x, y):
            send(viewport, msg, 1 if msg == 0x201 else 0, round(x) | (round(y) << 16))

        # Screen-space footprint, release and height confirmation for a floor and four walls.
        command(221)  # Top
        command(240)  # Disable grid rounding for the narrow walls
        command(204)  # Draw box
        for x, y, a, b, rise in ((.1,.2,.9,.8,-80),(.1,.2,.13,.8,90),(.87,.2,.9,.8,90),
                                  (.13,.2,.87,.25,90),(.13,.75,.87,.8,90)):
            mouse(0x201, w*x, h*y)
            mouse(0x200, w*a, h*b)
            mouse(0x202, w*a, h*b)
            mouse(0x200, w*a, h*b-rise)
            mouse(0x201, w*a, h*b-rise)
            mouse(0x202, w*a, h*b-rise)
        command(205)  # Link
        for x in (.1,.9):
            mouse(0x201, w*x, h/2)
            mouse(0x202, w*x, h/2)
        command(122)  # Light
        pane = ui.FindWindowExW(main, None, "STATIC", None)
        while pane and not (assets := ui.FindWindowExW(pane, None, "LISTBOX", None)):
            pane = ui.FindWindowExW(main, pane, "STATIC", None)
        assert pane
        send(assets, 0x186, 0)
        send(pane, 0x111, 2 << 16, assets)
        command(118)  # Duplicate
        command(114)  # Undo
        command(115)  # Redo
        command(114)
        command(110)  # Save
        data = json.loads(scene.read_bytes())
        assert len(data["entities"]) == 6 and data["entities"][-1]["mesh"] == "triangle.glb", data
        assert data["custom"] == initial["custom"] and len(data["lights"]) == 1
        assert data["edges"] == [[0, 1]], data
        saved = scene.read_bytes()
        command(124)  # Unsaved trigger
        command(106)  # Play
        wait_for(lambda: "Playtest ended" in text(log))
        assert "EDITOR_PREVIEW_OK" in text(log), text(log)
        assert scene.read_bytes() == saved and manifest.read_bytes() == saved_manifest
        command(114)
        send(main, 0x10)
        assert process.wait(5) == 0
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
    subprocess.run([exe, "--game", folder, "--screenshot", folder / "room.bmp"], check=True, timeout=30)
    assert scene.read_bytes() == saved
    print("Room drawn, linked, lit, meshed, saved, playtested with unsaved edits and reopened.")


with tempfile.TemporaryDirectory(prefix="Editor smoke ") as tmp:
    root = Path(tmp)
    shutil.copytree(source / "games", root / "games")
    for game in ("Arena", "Sandbox"):
        folder = root / "games" / game
        files = {f:f.read_bytes() for f in folder.rglob("*") if f.is_file()}
        shot = root / (game + ".bmp")
        sentinel = Path(str(shot) + ".viewport.bmp")
        sentinel.write_bytes(b"existing file")
        subprocess.run([exe, "--game", folder, "--screenshot", shot], check=True, timeout=50)
        assert sentinel.is_file() and sentinel.read_bytes() == b"existing file", "unrelated file clobbered"
        bmp = shot.read_bytes()
        assert bmp[:2] == b"BM"
        w,h = struct.unpack_from("<ii", bmp, 18)
        assert w >= 800 and abs(h) >= 500
        assert len(set(bmp[54::71])) >= 32
        assert all(f.read_bytes()==b for f,b in files.items())
        print(game, "editor smoke passed")
    (root / "Room").mkdir()
    run_editor(root / "Room")

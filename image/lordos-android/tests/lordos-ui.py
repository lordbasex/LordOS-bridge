# Copied from LordOS tools/vm/e2e/ui.py (same author, same licence) for boot-check.sh: it grabs the test VM's
# headless LordOS session over its remote.sock (root only), so a screenshot shows Android apps as LordOS windows.
# ui.py SOCK cmd... (run as root): drives a headless session over its remote.sock, as the remote desktop does
# (server/src/remote/proto.h), streaming frames in the background so several grabs work in one connection.
# Machines' bench copy of the Cloud bench's (cloud-e2e, tools/cloud/e2e/ui.py), with the whole US keyboard for typing
# into a guest (the VM window passes key codes through: the guest's layout, US in an installer, is the one that counts).
# cmds: dragtl:dx,dy,steps,hz[,png] unmax (see below) click:x,y dbl:x,y rclick:x,y move:x,y down:x,y up:x,y (drag: down, move…, up) wheel:x,y,steps combo:a+b key:code type:text wait:s grab:out.png
#       keyring:PASSWORD   (RP_KEYRING, as lord-sessiond after a login: opens or creates the session's keyring)
# From ~/cloud-drv.py on VM 116 (the Cloud UI agent's), plus keyring and frames only when a grab is asked.
import socket, struct, sys, time, threading, zlib
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.connect(sys.argv[1])
lock = threading.Lock()
def send(t, d=b""):
    with lock: s.sendall(struct.pack("<IB", 1 + len(d), t) + d)
KEYS = {c: k for c, k in zip("qwertyuiop", range(16, 26))}
KEYS.update({c: k for c, k in zip("asdfghjkl", range(30, 39))}); KEYS.update({c: k for c, k in zip("zxcvbnm", range(44, 51))})
KEYS.update({c: k for c, k in zip("1234567890", range(2, 12))})
KEYS.update({" ": 57, "-": 12, "=": 13, "[": 26, "]": 27, ";": 39, "'": 40, "`": 41, "\\": 43, ",": 51, ".": 52, "/": 53, "\n": 28, "\t": 15})
SHIFTED = {c: k for c, k in zip("!@#$%^&*()", range(2, 12))}
SHIFTED.update({"_": 12, "+": 13, "{": 26, "}": 27, ":": 39, '"': 40, "~": 41, "|": 43, "<": 51, ">": 52, "?": 53})
FB = {"w": 0, "h": 0, "px": None}
def recvn(n):
    b = b""
    while len(b) < n:
        c = s.recv(n - len(b))
        if not c: raise OSError("closed")
        b += c
    return b
def drain():
    try:
        while True:
            n, = struct.unpack("<I", recvn(4)); body = recvn(n); t = body[0]; p = body[1:]
            if t == 1: W, H = struct.unpack("<HH", p[:4]); FB.update(w=W, h=H, px=bytearray(W * H * 4))
            elif t == 2 and FB["px"] is not None:
                x, y, w, h = struct.unpack("<HHHH", p[:8]); d = p[8:]; W = FB["w"]
                for j in range(h):
                    o = ((y + j) * W + x) * 4; FB["px"][o:o + w * 4] = d[j * w * 4:(j + 1) * w * 4]
            elif t == 3: send(10)
    except OSError: pass
cmds = sys.argv[2:]
video = any(not a.startswith("keyring:") for a in cmds)
if video:
    threading.Thread(target=drain, daemon=True).start()
    send(32, struct.pack("<BBHI", 1, 0, 0, 8000)); send(35, b"\x01"); send(10)
def key(c, v): send(14, struct.pack("<HB", c, v)); time.sleep(0.04)
def drag_from(cx, cy, dx, dy, steps, hz):
    # press at cx,cy, then STEPS pointer events at HZ per second to cx-dx,cy-dy, release (the window's top-left
    # corner: it grows by dx,dy)
    send(11, struct.pack("<hh", cx, cy)); time.sleep(0.3); send(12, struct.pack("<BB", 0, 1)); time.sleep(0.05)
    for k in range(1, steps + 1):
        send(11, struct.pack("<hh", cx - dx * k // steps, cy - dy * k // steps)); time.sleep(1.0 / hz)
    time.sleep(0.05); send(12, struct.pack("<BB", 0, 0)); time.sleep(0.1)
def corner(what="dragtl"):
    W, H, px = FB["w"], FB["h"], bytes(FB["px"] or b"")
    if not px: print(what + ": no frame"); sys.exit(3)
    def rgb(x, y): o = (y * W + x) * 4; return px[o + 2], px[o + 1], px[o]
    near = lambda c, t: all(abs(c[i] - t[i]) <= 24 for i in range(3))
    RED, YEL, GRN = (255, 95, 87), (254, 188, 46), (40, 200, 64)
    hits = []
    for y in range(H - 1):
        for x in range(W - 48):
            if near(rgb(x, y), RED) and any(near(rgb(x + k, y), YEL) for k in (21, 22, 23)) \
                    and any(near(rgb(x + k, y), GRN) for k in (42, 43, 44, 45)):
                hits.append((x, y))
    if not hits: print(what + ": no focused window found"); sys.exit(4)
    # the red button's centre: the middle of the rows and columns where the three circles line up
    rx = [h[0] for h in hits]; ys = [h[1] for h in hits]
    if max(rx) - min(rx) > 14 or max(ys) - min(ys) > 14: print(what + ": more than one focused window"); sys.exit(5)
    return (min(rx) + max(rx)) // 2 - 21, (min(ys) + max(ys)) // 2 - 21
def unmax(y0):
    # maximized (the session remembers it per app): a double click on the title bar restores it
    send(11, struct.pack("<hh", FB["w"] // 2, y0 + 18)); time.sleep(0.15)
    for _ in range(2): send(12, struct.pack("<BB", 0, 1)); time.sleep(0.06); send(12, struct.pack("<BB", 0, 0)); time.sleep(0.06)
    time.sleep(1.5); send(10); time.sleep(0.8)
    print("restored a maximized window", flush=True)
def save(out):
    send(10); time.sleep(0.8)
    W, H, px = FB["w"], FB["h"], bytes(FB["px"] or b"")
    if not px: print(out, "no frame"); return
    raw = bytearray()
    for r in range(H):
        raw.append(0); row = px[r * W * 4:(r + 1) * W * 4]
        for i in range(0, len(row), 4): raw += bytes((row[i + 2], row[i + 1], row[i]))
    ch = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    open(out, "wb").write(b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) + ch(b"IDAT", zlib.compress(bytes(raw), 6)) + ch(b"IEND", b""))
    print(out, W, H, flush=True)
for a in cmds:
    c, _, v = a.partition(":")
    if c in ("click", "dbl"):
        x, y = (int(z) for z in v.split(",")); send(11, struct.pack("<hh", x, y)); time.sleep(0.15)
        for _ in range(2 if c == "dbl" else 1): send(12, struct.pack("<BB", 0, 1)); time.sleep(0.06); send(12, struct.pack("<BB", 0, 0)); time.sleep(0.06)
    elif c == "rclick":
        x, y = (int(z) for z in v.split(",")); send(11, struct.pack("<hh", x, y)); time.sleep(0.15)
        send(12, struct.pack("<BB", 2, 1)); time.sleep(0.06); send(12, struct.pack("<BB", 2, 0)); time.sleep(0.06)
    elif c == "move": x, y = (int(z) for z in v.split(",")); send(11, struct.pack("<hh", x, y)); time.sleep(0.05)
    elif c == "down": x, y = (int(z) for z in v.split(",")); send(11, struct.pack("<hh", x, y)); time.sleep(0.1); send(12, struct.pack("<BB", 0, 1)); time.sleep(0.06)
    elif c == "up": x, y = (int(z) for z in v.split(",")); send(11, struct.pack("<hh", x, y)); time.sleep(0.06); send(12, struct.pack("<BB", 0, 0)); time.sleep(0.06)
    elif c == "wheel":
        x, y, st = (int(z) for z in v.split(",")); send(11, struct.pack("<hh", x, y)); time.sleep(0.1)
        for _ in range(abs(st)): send(13, struct.pack("<b", -1 if st < 0 else 1)); time.sleep(0.05)
    elif c == "combo":
        ks = [int(k) for k in v.split("+")]
        for k in ks: key(k, 1)
        for k in reversed(ks): key(k, 0)
    elif c == "key": key(int(v), 1); key(int(v), 0)
    elif c == "type":
        for chh in v:
            if (chh.isupper() and chh.lower() in KEYS) or chh in SHIFTED:
                k = SHIFTED.get(chh) or KEYS[chh.lower()]; key(42, 1); key(k, 1); key(k, 0); key(42, 0)
            else: key(KEYS[chh], 1); key(KEYS[chh], 0)
    elif c == "wait":
        end = time.time() + float(v)
        while time.time() < end: send(10 if video else 10); time.sleep(0.2)
    elif c == "grab": save(v)
    elif c == "dragtl":
        # dragtl:DX,DY,STEPS,HZ[,PNG]: find the focused window by its title bar's coloured buttons (red, yellow and
        # green circles 21-22 px apart on one row; other windows' buttons are grey), press 3 px outside its
        # top-left corner (21 px up and left of the red button's centre), move by -DX,-DY (the window grows by DX,DY)
        # in STEPS pointer events at HZ per second, a person's drag stream, and release; prints the corner
        dx, dy, steps, hz, *png = v.split(","); dx, dy, steps, hz = (int(z) for z in (dx, dy, steps, hz))
        if png: save(png[0])
        else: send(10); time.sleep(0.8)
        x0, y0 = corner()
        if x0 <= 2:
            unmax(y0); x0, y0 = corner()
        # a growing drag stops 12 px below the top bar (y 40) and at the screen's left edge: a pointer in the top bar
        # maximizes the window, which the session then remembers for the app
        dx = min(dx, x0 - 3 - 2); dy = min(dy, y0 - 3 - 40)
        print("dragtl: window corner %d,%d grows by %d,%d" % (x0, y0, dx, dy), flush=True)
        drag_from(x0 - 3, y0 - 3, dx, dy, steps, hz)
    elif c == "unmax":
        # the focused window, restored if it is maximized
        send(10); time.sleep(0.8)
        x0, y0 = corner("unmax")
        if x0 <= 2: unmax(y0)
    elif c == "keyring": send(24, v.encode()); time.sleep(0.3)
    time.sleep(0.1)
if video: send(32, struct.pack("<BBHI", 0, 0, 0, 0))

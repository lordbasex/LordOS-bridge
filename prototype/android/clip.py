# clip.py SOCK cmd... — the session clipboard of a headless LordOS session, over its remote.sock (LordOS
# server/src/remote/proto.h: u32 length, u8 type, data), for the Android clipboard tests on test VMs only.
# Run as the session's user. cmds:
#   set:TEXT        RP_SETCLIP (15): put TEXT on the session clipboard, as a remote viewer's paste does
#   watch:SECONDS   print every RP_CLIP (6) the session sends (the session clipboard changed) until SECONDS pass
# The session sends RP_CLIP only to viewers that take the screen, so watch also asks for frames and acks them.
import socket, struct, sys, time

s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(sys.argv[1])


def send(t, d=b""):
    s.sendall(struct.pack("<IB", 1 + len(d), t) + d)


def recvn(n):
    b = b""
    while len(b) < n:
        c = s.recv(n - len(b))
        if not c:
            raise OSError("closed")
        b += c
    return b


def watch(seconds):
    send(10)                                    # RP_READY: start sending frames (and the clipboard)
    end = time.time() + seconds
    s.settimeout(0.5)
    while time.time() < end:
        try:
            n, = struct.unpack("<I", recvn(4))
            body = recvn(n)
        except socket.timeout:
            continue
        t = body[0]
        if t == 3:
            send(10)
        elif t == 6:
            txt = body[1:].decode("utf-8", "replace")
            print("CLIP %d bytes: %r" % (len(body) - 1, txt[:200]), flush=True)
    s.settimeout(None)


for a in sys.argv[2:]:
    c, _, v = a.partition(":")
    if c == "set":
        send(15, v.encode())
        time.sleep(0.3)
        print("set %d bytes" % len(v.encode()), flush=True)
    elif c == "watch":
        watch(float(v))

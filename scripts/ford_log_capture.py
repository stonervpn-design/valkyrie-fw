import serial, sys, time

port = sys.argv[1] if len(sys.argv) > 1 else "COM6"
dur = int(sys.argv[2]) if len(sys.argv) > 2 else 40

end = time.time() + 30
ser = None
while time.time() < end:
    try:
        ser = serial.Serial(port, 230400, timeout=0.2)
        break
    except Exception:
        time.sleep(1.0)
if not ser:
    print("PORT_NOT_READY"); sys.exit(1)

time.sleep(0.3)
ser.reset_input_buffer()
# handshake: ask for device_info to prove CLI works
ser.write(b"\r\n")
time.sleep(0.4)
ser.write(b"device_info\r\n")
time.sleep(1.0)
hello = ser.read(4000).decode("utf-8", "replace")
print("=== CLI probe (device_info head) ===", flush=True)
for ln in hello.splitlines():
    if any(k in ln for k in ("firmware_version","hardware_name","radio_stack","firmware_build")):
        print("  "+ln.strip(), flush=True)
print("=== starting log stream (level=debug). PRESS SEND NOW ===", flush=True)
ser.reset_input_buffer()
ser.write(b"log debug\r\n")

buf = b""
end = time.time() + dur
seen = 0
while time.time() < end:
    data = ser.read(512)
    if data:
        buf += data
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            s = line.decode("utf-8", "replace").rstrip("\r")
            if not s.strip():
                continue
            seen += 1
            tag = "<<<" if ("FORDV1" in s or "ord" in s or "Cnt" in s.lower()) else "   "
            print(tag, s, flush=True)
try:
    ser.write(b"\x03"); ser.close()
except Exception:
    pass
print(f"=== done, {seen} log lines ===", flush=True)

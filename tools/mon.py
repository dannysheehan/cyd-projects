import serial, sys, time
dev = sys.argv[2] if len(sys.argv) > 2 else "/dev/ttyUSB0"
p = serial.Serial(); p.port = dev; p.baudrate = 115200; p.timeout = 0.5; p.dtr = False; p.rts = False; p.open()
if "--noreset" not in sys.argv:
    p.rts = True; time.sleep(0.1); p.rts = False
end = time.time() + float(sys.argv[1])
while time.time() < end:
    l = p.readline()
    if l: print(l.decode("utf-8", "replace").rstrip(), flush=True)

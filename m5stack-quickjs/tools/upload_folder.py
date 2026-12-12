#!/usr/bin/env python3
"""Upload a complete apps folder over the M5Stack serial protocol."""
import argparse
import os
import time

import serial


def files_under(folder):
    for root, _, names in os.walk(folder):
        for name in sorted(names):
            source = os.path.join(root, name)
            relative = os.path.relpath(source, folder).replace(os.sep, "/")
            yield source, relative


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("folder", help="folder to upload")
    parser.add_argument("--port", default="/dev/ttyUSB0")
    parser.add_argument("--baud", type=int, default=115200)
    args = parser.parse_args()

    files = list(files_under(args.folder))
    # Sort files so that main.js is uploaded last
    files.sort(key=lambda x: 1 if x[1] == "main.js" else 0)

    with serial.Serial(args.port, args.baud, timeout=1, write_timeout=10) as port:
        time.sleep(1)
        for source, relative in files:
            data = open(source, "rb").read()
            if len(data) > 1024 * 1024:
                raise ValueError(f"file too large: {relative}")
            
            # Clear buffer before sending command to avoid reading old logs as replies
            port.reset_input_buffer()
            
            port.write(f"PUT {relative} {len(data)}\n".encode())
            port.write(data)
            port.flush()
            
            # Read until "OK" is found or timeout
            start_time = time.time()
            while True:
                if time.time() - start_time > 5:
                    raise RuntimeError(f"timeout waiting for OK from device for {relative}")
                
                line = port.readline().decode(errors="replace").strip()
                if not line:
                    continue
                if line == "OK":
                    break
                # Otherwise it's just a log message, ignore and keep reading
                
            print(f"uploaded {relative} ({len(data)} bytes)")


if __name__ == "__main__":
    main()

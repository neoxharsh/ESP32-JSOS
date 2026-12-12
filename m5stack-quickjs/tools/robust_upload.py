#!/usr/bin/env python3
import os
import time
import serial

def upload_files(folder, port_name='/dev/ttyUSB0', baud=115200):
    files = [f for f in sorted(os.listdir(folder)) if f.endswith('.js')]
    
    try:
        # Open port and wait for device to stabilize
        ser = serial.Serial(port_name, baud, timeout=2)
        time.sleep(2)
        
        for filename in files:
            path = os.path.join(folder, filename)
            size = os.path.getsize(path)
            print(f"Uploading {filename} ({size} bytes)...", end='', flush=True)
            
            # Clear buffer
            ser.reset_input_buffer()
            
            # Send PUT command
            ser.write(f"PUT {filename} {size}\n".encode())
            time.sleep(0.1)
            
            # Send file data
            with open(path, 'rb') as f:
                ser.write(f.read())
            ser.flush()
            
            # Wait for OK
            start = time.time()
            success = False
            while time.time() - start < 10:
                line = ser.readline().decode(errors='replace').strip()
                if line == "OK":
                    success = True
                    break
                if line:
                    print(f"\n[Device Log]: {line}")
            
            if success:
                print(" Done")
            else:
                print(" FAILED")
                
        ser.close()
    except Exception as e:
        print(f"\nError: {e}")

if __name__ == "__main__":
    upload_files('/home/neoxharsh/Projects/ESP32-JSOS/m5stack-quickjs/apps')

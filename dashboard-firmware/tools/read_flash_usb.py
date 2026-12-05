"""Read the whole 4 MB flash of the CDC+HID board (backup before a partition change). v2.5."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import time
import serial
from serial.tools import list_ports


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--port',default='/dev/ttyACM1')
    parser.add_argument('--out',type=Path,required=True)
    parser.add_argument('--size',default='0x160000')  # bootloader..end of the v2.4 app (huge_app slot is 3 MB, image ~1.34 MB)
    parser.add_argument('--baud',default='460800')
    args=parser.parse_args()
    args.port=str(Path(args.port).resolve())
    packages=Path(os.environ.get('PLATFORMIO_PACKAGES_DIR',Path.home()/'.platformio/packages'))
    tool=packages/'tool-esptoolpy'
    port=next((p for p in list_ports.comports() if p.device==args.port),None)
    if port is None or port.vid!=0x303A:
        raise RuntimeError('Selected port is not an Espressif device: '+args.port)
    if 'ESP UI Touch Keyboard' in (port.product or port.description):
        print('Requesting bootloader through USB CDC (1200 baud)',flush=True)
        try:
            link=serial.Serial(args.port,1200,timeout=.2,write_timeout=1)
            time.sleep(.15);link.close()
        except serial.SerialException:
            pass  # The device disconnects as it switches USB peripherals.
        until=time.monotonic()+8
        while time.monotonic()<until:
            current=next((p for p in list_ports.comports() if p.device==args.port),None)
            if current and current.vid==0x303A and 'ESP UI Touch Keyboard' not in (current.product or current.description):break
            time.sleep(.1)
        else:raise RuntimeError('USB bootloader did not enumerate')
    sys.path.insert(0,str(tool))
    from esptool.targets.esp32s3 import ESP32S3ROM
    until=time.monotonic()+10
    while True:  # udev may still be applying permissions to the re-enumerated port
        try:link=serial.Serial(args.port,115200,timeout=1,write_timeout=1);break
        except serial.SerialException:
            if time.monotonic()>until:raise
            time.sleep(.3)
    try:
        esp=ESP32S3ROM(link)
        esp.connect(mode='usb_reset',attempts=3)
        # Arduino 2.0.17 sets this volatile RTC bit for software downloads.
        # Clear it while remaining in ROM, before the full flash/reset cycle.
        esp.write_reg(esp.RTC_CNTL_OPTION1_REG,0,esp.RTC_CNTL_FORCE_DOWNLOAD_BOOT_MASK)
    finally:link.close()
    command=[sys.executable,str(tool/'esptool.py'),'--chip','esp32s3','--port',args.port,
             '--baud',str(args.baud),'--no-stub','--before','default_reset','--after','hard_reset',
             'read_flash','0x0',args.size,str(args.out)]
    subprocess.run(command,check=True)

if __name__=='__main__':main()

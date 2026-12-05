"""Flash the CDC+HID board and leave software download mode automatically."""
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
    parser.add_argument('--build-dir',type=Path,required=True)
    parser.add_argument('--baud',default='460800')
    args=parser.parse_args()
    args.port=str(Path(args.port).resolve())
    packages=Path(os.environ.get('PLATFORMIO_PACKAGES_DIR',Path.home()/'.platformio/packages'))
    tool=packages/'tool-esptoolpy'
    boot_app=packages/'framework-arduinoespressif32/tools/partitions/boot_app0.bin'
    images=[('0x0',args.build_dir/'bootloader.bin'),('0x8000',args.build_dir/'partitions.bin'),
            ('0xe000',boot_app),('0x10000',args.build_dir/'firmware.bin')]
    for _,path in images:
        if not path.is_file():raise RuntimeError('Missing image: '+str(path))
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
    link=serial.Serial(args.port,115200,timeout=1,write_timeout=1)
    try:
        esp=ESP32S3ROM(link)
        esp.connect(mode='usb_reset',attempts=3)
        # Arduino 2.0.17 sets this volatile RTC bit for software downloads.
        # Clear it while remaining in ROM, before the full flash/reset cycle.
        esp.write_reg(esp.RTC_CNTL_OPTION1_REG,0,esp.RTC_CNTL_FORCE_DOWNLOAD_BOOT_MASK)
    finally:link.close()
    command=[sys.executable,str(tool/'esptool.py'),'--chip','esp32s3','--port',args.port,
             '--baud',str(args.baud),'--no-stub','--before','default_reset','--after','hard_reset',
             'write_flash','-z','--flash_mode','dio','--flash_freq','80m','--flash_size','4MB']
    for address,path in images:command.extend([address,str(path)])
    subprocess.run(command,check=True)


if __name__=='__main__':main()

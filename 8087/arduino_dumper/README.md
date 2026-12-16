# Intel 8087 Microcode Dumper

This PlatformIO project contains the ArduinoX86 firmware and Python script used for the
[QS0 microcode dump](../8087-raw-qs0-dump.txt) on 2026-12-16. It requires a GIGA R1 WIFI with the
a ArduinoX86 808x v1.1 shield and a modified 808x shield stacked on top for the 8087. 

I haven't yet documented the modifications required for the 8087 shield, so if you actually want to
reproduce this, open an issue.

The FPU used was an `Intel QC8087-3 I4370035`.

## Build and run

Run these commands from this folder with PlatformIO Core and Python 3 installed. Replace `COMXX`
with the board's serial port.

```sh
python -m pip install -r requirements.txt
pio run
pio run --target upload --upload-port COMXX
python scripts/probe_8087.py --port COMXX --output capture
```

The script checks for the firmware ID `GIGA-8087-QS 3`. Use a new output directory for every run. To
also sweep six-bit patterns and timings before and after `RESET` release, add `--sweep` to the 
Python command.

The build used PlatformIO Core 6.2.0, ST STM32 19.2.0, Arduino Mbed 4.3.1 and Arm GCC 7.2.1.

## QS0 Microcode Readout

**Leave the 8086 socket empty.** Power down before changing chips. The probe drives QS0 and QS1
directly, so an installed CPU could drive those same wires. The 8087 receives a continuous clock
during each capture.

The probe holds RESET (D5) high and QS1 (D8) low. It drives QS0 (D9) **HLLHLH** over six consecutive
clocks, then holds `QS0` high. In the [first recorded run](../8087-microcode-dump.html), the 
trigger sequence occupies clocks 4–9. 

The first complete period starts at clock 12 and ends at clock 2059, counting from zero.

The script checks three periods in each of 16 captures, varying the trigger offset, sampling phase,
data pin bias and `BHE` bias. 

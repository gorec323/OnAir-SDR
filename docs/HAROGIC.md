# Harogic SAE-90 and the other HTRA analysers

**Experimental, receive only. Written from Harogic's API header (API 0.55) and SAStudio 4's profile, checked against a stand-in
library and then run on a real SAE-90 (USB, API 0.55.58) under Linux: FM broadcast decodes at 100 % quality with stereo and RDS,
open/close and retune cycles repeat without a fault, the analyser reaches the listed GUI and CLI, and the DVB-T/T2 path runs but had
no signal to lock to in that location. See "First hardware run" below for what to look at.**

OnAir drives Harogic's real-time spectrum analysers through **Harogic's HTRA API**, the C library behind SAStudio 4. OnAir does not
ship it; it is loaded at run time when it is installed.

## Install

1. Install Harogic's API and its USB driver:
   - Linux: Harogic's driver package builds and installs the library into `/opt/htraapi` (headers in `/opt/htraapi/inc`, libraries in
     `/opt/htraapi/lib/<arch>/`) and adds its udev rules (`htra-cyusb.rules`: USB vendors `6430`, `367f`, `04b5`). SAStudio 4 for
     Linux carries the same library in its own `lib` folder.
   - Windows: the vendor's package (`HTRA_API\x64\htra_api`) or the `bin` folder of SAStudio 4 holds `htra_api.dll` with the DLLs it
     needs (`libliquid.dll`, `vcomp140.dll`, `vcruntime140.dll`; `libiomp5md.dll` and `libmkl.dll` sit in the same folder). Its USB
     driver is in `HTRA_Driver`: run `Install_Driver.bat` in `Win10_x64` (a Cypress CYUSB3 driver; Windows 11 uses the Win10 one).
2. Close **SAStudio**: an analyser can be open in one program at a time.
3. Start OnAir and press the refresh button next to the radio list. The analyser appears as
   `Harogic SAE-90 (E90 R2) <UID> (experimental)`.

OnAir looks for the library in these places:

- `ONAIR_HTRA_DIR` (a folder that holds `libhtraapi.so` on Linux, `htra_api.dll` on Windows), if set.
- Linux: `/opt/htraapi/lib/x86_64`, `/opt/htraapi/lib/aarch64`, `/opt/htraapi/lib/armv7` (also the `lib64` spellings),
  `/opt/htraapi/lib`, `/usr/local/lib`, `/usr/lib` (and the Debian multiarch folders).
- Windows: next to OnAir's program file (`dect2.exe`), in the OnAir codecs folders, in `%ProgramFiles%\PothosSDR\bin` and the other
  folders of the vendor installers; the DLL is loaded by its full path there, so its own folder must hold `libliquid.dll`,
  `vcomp140.dll` and `vcruntime140.dll`. Copy `htra_api.dll` with those DLLs next to `dect2.exe` (or into a codecs folder), or set
  `ONAIR_HTRA_DIR` to the folder that holds it. The name `htraapi.dll` is accepted too.
- Then `libhtraapi.so.0` / `libhtraapi.so` wherever the loader finds them, and `htra_api.dll` by bare name through `PATH` on Windows.

The calibration folder (`CalFile`, with `<model>_<uid>_rfacal.txt`) is read by the library from the folder of the program. On first
open OnAir looks for it in `ONAIR_HTRA_CAL_DIR`, `ONAIR_HTRA_DIR/CalFile`, the library's own folder (the vendor's package keeps one
there) and, on Linux, `/opt/htraapi/CalFile`, and copies it next to the program when it is missing.

The Windows library (`htra_api.dll`, API 0.55.63 of the vendor's `HTRA_API` package) has the same structure layouts and the same
enumerator values as the Linux one (0.55.58) and exports every function the driver loads; the driver and the stand-in library compile
for Windows with MinGW. A run on a real Windows machine has not been done yet.

The log (the terminal, or `onair.log` on Windows) says which library was loaded, and how many analysers the API lists. Without the
library the analyser is not listed; when one is plugged in (USB vendors `6430`, `367f`, `04b5`), the radio list and Help > Hardware
say what to install.

## What it does

- **IQ, not just a spectrum.** The analyser is used in its IQS ("time domain stream") mode: int16 I/Q at the converter's rate divided
  by an integer decimation factor. OnAir asks for the rate the mode needs and takes the **smallest rate at or above** it:
  `decimation = floor(native rate / asked rate)`. The native rate is the one the analyser reports (122.88 Msps on the SAE-90 profile);
  the SAE-90 then rounds the decimation it is given **up to a power of two** (asked 12, got 8; asked 30, got 16; asked 51, got 32),
  so the stream can run up to twice as fast as asked. The rate that is actually in use is the one the library reports back, and the
  log line (`streams at ... Msps (decimation ... of ...)`) shows it, not the request.
- **Gain = reference level.** The gain slider sets the analyser's reference level: 0 dB = 0 dBm, each dB more is 1 dB lower
  (100 dB = -100 dBm). The samples are int16 counts that the library scales to volts (`IQS_ScaleToV`); OnAir divides by the amplitude
  of the reference level, so a signal at the reference level is 1.0, the same convention as the Tektronix RSA driver.
- **Retunes** reconfigure the stream (`IQS_Configuration`), which stops the acquisition, applies the frequency and the level and
  starts it again; the stream thread waits for the packet in flight (the bus timeout is 500 ms) and the acquisition is given 100 ms
  to settle before the new configuration, so a retune costs at most about 0.6 s. A change of the sample rate stops and restarts the stream as for OnAir's other radios.
- **Radio settings:** frequency correction (ppm), analogue IF bandwidth (Auto: the widest, 80 or 100 MHz by model; 40 MHz), the
  preamplifier (Auto / Off), the analyser's DC removal (Off by default: decoders need the signal at 0 Hz; OnAir removes the DC spike
  itself), IQ correction (Off / Auto), the reference clock (Internal / External) and a fixed attenuator (-1 = automatic, from the
  reference level; 0 to 30 dB).
- **The stream is triggered, not free-running.** The analyser delivers continuous adaptive packets only with the bus trigger
  (`TriggerSource = Bus` and `IQS_BusTriggerStart` after every configuration); with the free-run source `IQS_GetIQStream` blocks and
  never returns in the SAStudio example. An SAE-90 also does not survive a configuration while the acquisition is still running, so
  the trigger is stopped, the acquisition allowed to settle and only then reconfigured. The IF-overflow flag of each packet is shown
  on the status line.
- An unplugged analyser is looked for and opened again every second until it is back, as for OnAir's other radios.

## First hardware run (SAE-90)

These are the points to check first; the log says what happened at each step.

1. **Listing.** `Harogic: the HTRA API lists 1 analyser(s)` and a line with the model, UID, MCU/FPGA versions and the API version.
   If the analyser is absent while SAStudio sees it, the log says which library was loaded: compare with `ldd` on it.
2. **Open.** `Harogic: opened ...` then `Harogic: streams at ... Msps (decimation ..., bandwidth ..., reference level ...)`. The
   analyser opens, configures and streams with the bus trigger straight away; if no samples arrive, the start fails with "no samples
   arrived within 5 s". The trigger source and `IQS_BusTriggerStart` after each `IQS_Configuration` are what make the stream start
   at all: with the free-run source the call blocks for good.
3. **Tone and side.** FM broadcast: a station should be on its frequency and not mirrored (I and Q are read as the library interleaves
   them; the tests check the order with a tone at +rate/8).
4. **Level.** Move the gain slider: the level (and the reference level in the log) should follow. If the status line says the IF is
   overfilled, the reference level is too low for the signal.
5. **Rates.** Try a narrow mode (FM, 2 Msps) and a wide one (DVB-T2, 8 MHz). No "the radio now runs at" surprise: the rate is reported
   back from the library.
6. **Retune and stop.** Type frequencies far apart, then Stop and Play ten times; a stop should take at most about half a second (the
   bus timeout), and the analyser should be released for SAStudio.

If something does not work, the terminal output (or `onair.log`) is what to send with a report: it names the library, the model and
the status code of every failed call with its meaning.

## Tests

`tests/source/test_harogic.cpp` and `tests/source/test_harogic_missing.cpp` run the driver against `tests/source/harogic_fake.cpp`, a
stand-in library with the same function names: the list and its model names, the decimation for a rate (the smallest rate at or above
the ask), the reference level and the sample scale, the order of I and Q (a tone at +rate/8), a retune, a new rate, an overloaded IF,
a stop that closes the analyser, a start while the bus is busy, two analysers on the bus, and a missing library.

```sh
ctest --test-dir build -R '^harogic' --output-on-failure
```

## Files

- `core/src/source/source_harogic.cpp` — the driver.
- `core/src/source/htra_api_min.h` — the structures and functions it uses, copied field for field from Harogic's `htra_api.h`.
- `tests/source/harogic_fake.cpp`, `tests/source/test_harogic.cpp`, `tests/source/test_harogic_missing.cpp` — the stand-in and the tests.

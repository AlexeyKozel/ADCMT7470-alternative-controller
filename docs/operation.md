# Building and operating an owner configuration

## Rebuild the software

Start with the [PL build](antminer-afe-pl.md). Preserve its reports unchanged. Use Linux or WSL with Bash, Python 3.11+, kernel build prerequisites, dtc, mkimage, dumpimage and OpenSSL. Set SDK to a prepared directory containing:

* `out_antminer_s9_x16` with the Buildroot ARM Linux cross-toolchain, target tree, linux-custom and BusyBox 1.37.0 build sources
* `s9-verify-lib` and `s9-tls-3.6.2` for verification and TLS

See [owner build](../tools/s9_owner.py) for exact expected inputs. No dependencies are fetched. Preparing an equivalent SDK from scratch is outside this snapshot. Use a new directory for each kit.

```bash
SDK="$HOME/7470_build"
args=(--pl build/ownerpl --sdk "$SDK" --kit build/my-kit)
python3 -B tools/s9_owner.py build "${args[@]}"
python3 -B tools/s9_owner.py check "${args[@]}"
python3 -B tools/s9_owner.py rebuild "${args[@]}"
python3 -B tools/test_owner_clean.py "$SDK" build/ownerpl build/my-kit
```

Keep a trusted copy of owner-manifest.json separately. It records input hashes and outputs with qualified=false. Verification rejects changed inputs. A rebuild compares s9-post, s9d.bin, s9-web, verify, discovery, scan, zcip, libatomic.so.1 and the manifest. Reproducing this kit assumes fixed PL output, SDK and tools. New synthesis or a different SDK can change hashes. Qualification of project bench images is separate.

## Initial Setup

Create a private profile outside the checkout. Substitute a unique serial, mains frequency and the intended certificate address. The example uses a documentation address.

```bash
umask 077
profile="$HOME/my-7470-private"
python3 -B tools/initial_setup.py --output "$profile" --serial 123456789 --hz 50 --address 192.0.2.10
PYTHONPATH=tools python3 -B -c 'from pathlib import Path
import sys
from initial_setup import read_owner
from s9_web_identity import provision
p=Path(sys.argv[1])
m=read_owner(p)
provision(p/"web",str(m["serial"]).zfill(9),m["address"])' "$profile"
```

Keep references.json and references.s9p together. Protect web/tls.key, web/tls.crt, web/web.verifier and the initial password. Supply a unique Dropbear host key as host, the operator public key as operator.pub and the RSA-3072 verification key as signing.pub. Keep signing and operator private keys outside the build. Reuse this private profile for repeatable images. Changing the certificate or password salt changes the output.

```bash
python3 -B tools/s9_owner.py image "${args[@]}" --profile "$profile" \
  --generation 59 --output "$HOME/my-7470-private-v59"
```

Generation 59 is an example. The output directory contains private device data. Do not publish it. This command builds a slot locally. Bootloader installation, flashing and recovery require a separate board-specific procedure.

## Commissioning

Leave both inputs free of sources and jumpers during POST. DHCP is the initial default. A stored network profile takes precedence. The serial determines the initial local MAC. The certificate address does not configure static IP.

A new profile starts with nominal internal references of 7.2 V and 10 kΩ. Optional `--vref` (V) and `--ohm` (Ω) accept independently known internal values. Inspect vrefStatus and rrefStatus in /api/state or /api/calibration. NOMINAL means a default was used. ASSIGNED records an explicit value. CALIBRATED records confirmed external calibration in both journal copies.

On a fresh system run a full ACAL from the calibration panel after POST with external sources disconnected. Resistance operations can source current. ACAL creates working coefficients. UNCALIBRATED permits functional measurements after this step. Accuracy requires external standards. Zero calibration and ACAL do not certify either reference. On subsequent boots the instrument restores existing calibration data.

## Calibration and ADC profiles

On the Calibration page, select the terminal side before zero calibration. A full zero run estimates 19 offsets on that side. The first pair on each range is checked and discarded, then the controller averages ten accepted pairs and reports their sample standard deviation. Review the results before applying them. A normal reading does not run this zero series.

The resistance calibration uses its own gain ratios. Two extra observations on the internal ladder link the ×1, ×10 and ×100 paths. The two lowest currents on the internal 1 MΩ resistor use relay K6 to measure a zero on either side of the loaded interval. The test current can remain active while the resistor is disconnected.

The **INL** switch in Calibration requires operator access. Leave it off unless you have a checked correction curve for your converter. This distribution supplies no calibration table. Loading a preview does not apply the curve. Switching in either direction runs a full DC voltage and resistance ACAL. The controller commits the selection with the matching coefficients and restores it at power-up. A new profile needs its own FRONT and REAR zeros. The corrected profile has a working snapshot. The external journal retains the BYPASS history.

With correction enabled, use 50 Hz and 10 or 100 PLC. Both settings use physical 200 ms conversions. The controller rejects unsupported conversion times with SCPI error `-221`. Raw diagnostic pairs remain raw. The session replay command only recalculates a captured buffer. See the [SCPI reference](scpi-commands.en.md) and [per-conversion interpolation](../firmware/afe_inl.h).

Older builds may read only the BYPASS bank. Record settings, profile and calibration state before changing builds.

## Remote operation

Use the web panel or SCPI over raw TCP port 5025, VXI-11 or HiSLIP. With Python and PyVISA installed and a working VISA backend, query identity first.

```python
import pyvisa

rm = pyvisa.ResourceManager()
with rm.open_resource("TCPIP0::192.0.2.10::5025::SOCKET") as meter:
    meter.write_termination = meter.read_termination = "\n"
    meter.timeout = 10000
    print(meter.query("*IDN?"))
rm.close()
```

For a DC voltage test with a suitable source use `CONF:VOLT:DC 10,DEF` followed by `READ?`. Allow time for integration, autozero and all requested samples. After an aborted acquisition with no buffered results, FETC? can leave error −230 without a data response. Check state and the error queue before retrying. See the [SCPI reference](scpi-commands.en.md).

# Strain Gauge Scope

Run this from the repository root.

```sh
python3 -m http.server 8765 --bind 127.0.0.1 --directory scope
```

Open [the scope](http://127.0.0.1:8765/) in desktop Chrome or Edge.
Close any other serial monitor, click **Connect USB**, and choose the Pico.
Use **Demo** to explore the controls without the board.

## Firmware

The existing `strain-gauge.uf2` sends about four snapshots per second.
For continuous acquisition, build and flash `strain-gauge-scope.uf2`
using the usual RP2040 BOOTSEL process.

```sh
cmake -S strain-gauge -B strain-gauge/build
cmake --build strain-gauge/build --target strain-gauge-scope
```

The scope build runs the ADC self-test first. It then sends eight signed samples
per frame at the selected ADC rate. The default is 4 kS/s per channel. The USB link
does not save samples to disk. The display keeps up to five seconds of
history and retains peaks when several samples share a horizontal pixel.

- Click CH0 through CH7 to show or hide individual traces.
- Choose **10 ms** or **25 ms** to look at a short transient.
- **Sample rate** selects 1, 2, 4 or 8 kS/s per channel. Changing it starts a
  fresh plotting window at the new rate.
- **View refresh** sets how often the plot redraws, from 1 to 60 Hz.
  The default is 30 Hz. The ADC and USB stream continue at the selected sample rate.
- **Pause** holds the current view while samples continue arriving.
- **Center traces** subtracts each trace's visible-window mean for plotting.
  Readouts below the plot still show the latest differential voltage.
- The Y axis always includes zero. **Lock Y axis** holds the current voltage
  range until you unlock it. Values outside that range are clipped.
- **Y range** overrides autoscaling with fixed symmetric limits. Choose
  **Auto** to make **Lock Y axis** available again.
- **Missing** counts sequence gaps in the full-rate stream. Snapshot firmware
  has no sequence counter.

Sample values are in mV using the ADC's nominal 1.2 V internal reference and
unity gain. The time axis uses the firmware's nominal sampling interval.

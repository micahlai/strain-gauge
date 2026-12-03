# ADS131M08 bench test

Build the `strain-gauge` target with the Raspberry Pi Pico SDK for RP2040. Flash
`build/strain-gauge.uf2` in BOOTSEL mode and open the board's USB serial port.
The test starts when the terminal connects. Reset the board to rerun the self-test.

The internal test runs with all strain gauges disconnected. On the attached
schematic, C10 is the 0.22 µF capacitor from ADC CAP to ground. Confirm C10 is
populated on the board being tested.

1. Look for `PASS SPI ID 0x28xx` and `PASS register readback`.
2. Each channel should report `PASS internal test` with signed codes near
   +1,118,481 and −1,118,481. The firmware applies a ±10% bench tolerance and
   checks the SPI output CRC and data-ready status during capture.
3. After the internal test, the ADC switches back to its input pins and prints
   four rows of signed raw codes per second, ordered CH0 through CH7. Applying
   a known input or loading a connected gauge should change that channel's
   code. Floating inputs have no expected code.

The firmware uses unity gain, the ADC's internal reference and a nominal
4 kSPS conversion rate with the board's 8.192 MHz oscillator. That rate gives
headroom for polling and CRC. The USB output is a periodic snapshot. The
internal test exercises the ADC and SPI connection independently of the
bridges and the external reference on REFIN.

| Signal | RP2040 GPIO |
| --- | --- |
| ADC oscillator OE | GP6 |
| Excitation LDO EN | GP7 |
| ADC DOUT / SPI1 RX | GP12 |
| ADC CS | GP13 |
| ADC SCLK | GP14 |
| ADC DIN / SPI1 TX | GP15 |
| ADC SYNC/RESET | GP19 |
| ADC DRDY | GP21 |

A CRC or device ID error points to ADC power, CLKIN or SPI communication.
A DRDY timeout after successful register readback points to GP21 or to the
ADC failing to produce conversions. After a communication failure, the
firmware reports the error and retries from reset.

[Texas Instruments ADS131M08 datasheet](https://www.ti.com/lit/ds/symlink/ads131m08.pdf)

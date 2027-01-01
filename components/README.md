# KAUF External Components

Components in this folder can be added to your ESPHome project using the following yaml:

```
external_components:
  - source:
      type: git
      url: https://github.com/KaufHA/common
    components: [ ddp, kauf_hlw8012 ]
    refresh: always
```

`components:` is a comma-separated list of components that you actually want to add.  You can remove the `components:` line to import all components, but that is not recommended.

The components which might be particularly interesting to you are described below.  All other components are probably not going to be worth trying to use outside of our specific yaml packages.

## DDP

The DDP component will allow your light to accept DDP packets from WLED, xLights, etc.  Currently, only RGB (3 channels per pixel) is supported.

### Installation and Usage

(1) Import the DDP component into your project as an external component using the following yaml:

```
external_components:
  - source:
      type: git
      url: https://github.com/KaufHA/common
    components: [ ddp ]
    refresh: always
```

(2) Configure `ddp:` at the top level of your yaml file with a `lights:` list pointing at one or more light entities. Each target automatically detects whether `light_id` is an addressable strip or a single RGB/RGBW light.

Optional top-level `ddp:` configuration:
- **stats_interval** (*Optional*, [Time](https://esphome.io/guides/configuration-types.html#config-time)): Log debug stats (packets/sec, last packet size, source) with the specified interval. Defaults to `0s` which disables stats collection/logging.
- **lights** (*Optional*, list): List of light targets to receive DDP data in order from the UDP packet payload.

Per-light configuration variables under `lights:`:
- **light_id** (**Required**, ID): The `id:` of the light entity to drive (works for both addressable strips and single RGB/RGBW lights).
- **timeout** (*Optional*, [Time](https://esphome.io/guides/configuration-types.html#config-time)): A duration of time after which, if no DDP packets are received, the light automatically restores its previous state (previous Home Assistant color/brightness if it was ON, or turns back OFF if it was OFF). Defaults to `10s`. Set to `0s` to disable timeout.
- **disable_gamma** (*Optional*, boolean): If true, gamma will be disabled for color values received via DDP. Defaults to `true`.
- **brightness_scaling** (*Optional*): Control whether and how DDP values will be scaled by the Home Assistant light entity brightness.
  - `NONE` (default) - DDP values will be displayed as received without being scaled based on the Home Assistant entity brightness.
  - `MULTIPLY` - Reserved option (currently leaves brightness unscaled on addressable lights, matching previous behavior).
  - `PIXEL` - Each pixel will individually be scaled up or down to the brightness of the Home Assistant light entity.
  - `STRIP` - Each strip will be scaled up or down so that the brightest pixel of the strip is at the brightness of the Home Assistant light entity. `PIXEL` and `STRIP` are the same for bulbs.
  - `PACKET` - Each entire packet will be scaled so that the brightest pixel of the packet is at the brightness of the Home Assistant light entity. `PACKET` and `STRIP` are the same for devices with one LED strip.
- **active_sensor** (*Optional*, boolean or mapping): Creates a binary sensor to show if DDP is actively driving the output (`ON`) or idle/restored (`OFF`). Set to `true` to create the binary sensor (default name `DDP Active`), or pass a mapping with `name: My Custom Sensor Name`.
- **enabled_switch** (*Optional*, boolean or mapping): Creates a switch to allow or ignore incoming DDP packets from Home Assistant (`default_restore_mode: RESTORE_DEFAULT_ON`). Turning it off mid-stream immediately restores the light. Set to `true` (default name `DDP`) or pass a mapping with `name: My Custom Switch Name`.

Single RGB/RGBW light example:

```yaml
ddp:
  lights:
    - light_id: kauf_light
      timeout: 10s
      disable_gamma: true
      brightness_scaling: none

light:
  - platform: rgb
    name: "Test DDP Bulb"
    id: kauf_light
    red: pwm_red
    green: pwm_green
    blue: pwm_blue
```

Addressable strip example:

```yaml
ddp:
  lights:
    - light_id: test_strip
      timeout: 2500ms
      disable_gamma: true
      brightness_scaling: none
      active_sensor: true
      enabled_switch: true

light:
  - platform: neopixelbus
    id: test_strip
    type: GRB
    variant: WS2811
    pin: D1
    num_leds: 10
    name: "Test DDP Strip"
```
> **NOTE**: The [NeoPixelBus](https://esphome.io/components/light/neopixelbus/) component does not currently work with the ESP-IDF Framework. Instead, you can use the [ESP32 RMT LED Strip](https://esphome.io/components/light/esp32_rmt_led_strip/) or [SPI LED Strip Light](https://esphome.io/components/light/spi_led_strip/) components.

(3) Stream DDP data directly to the device's IP on UDP port `4048`. No light effect needs to be selected in Home Assistant — the light turns on automatically when packets arrive and restores its previous ON/OFF state after `timeout`. Use the optional `enabled_switch` if you want to temporarily ignore incoming DDP traffic.

This component is a work in progress with only basic functionality completed so far.  Still to implement:
- Chain or Tree excess DDP pixels, i.e., forward unused pixel data to subsequent IP addresses.

### DDP Troubleshooting

For now, the DDP component requires a data offset of zero, since someone had issues with a bulb receiving packets not intended for the bulb.  The only convenient way to filter these out was to filter any packet with a non-zero data offset.  You can get xLights to always send out a zero offset by unchecking "Keep Channel Numbers" for each device.

If anyone can explain the specific definition of the data offset field and how it should be used, that would be appreciated.  The spec only really explains its use either with loading data from local storage or with DMX legacy mode.  It makes no sense how xLights can send the same packet with different data offsets and have both be valid under the spec.

[DDP Spec](http://www.3waylabs.com/ddp/)

### Additional Notes on Header Fields

Currently, neither xLights nor WLED appear to follow the DDP header specification.  In particular, when sending RGB data, the data type field is not set properly.  Therefore, this component does not look at the data type field to determine number of channels and instead always just presumes RGB data.  There is no plan to modify this behavior until someone lets us know that it is needed.

The timecode field is not handled, and all received packets are presumed to not have a timecode field without checking.  Neither WLED nor xLights utilize the timecode field and since they don't follow the header spec in other ways we don't want to depend on the timecode flag being accurate.  Therefore, if data packets are sent with timecodes, the RGB data will be misinterpreted.  If this behavior becomes a problem for someone, let us know.


## KAUF_HLW8012

The kauf_hlw8012 component is a drop-in alternative to ESPHome's stock [hlw8012](https://esphome.io/components/sensor/hlw8012/) component, for devices with an HLW8012, CSE7759, or BL0937 power-monitoring chip. It was written for KAUF plugs but works on any device with one of these chips. Compared to the stock component:

- **Power is averaged over the update interval.** Each Power report is calculated from the energy the chip measured since the last report, including the partial pulses at each end. A steady load gives a steady reading, and a load that cycles on and off within the interval (a heater, a fridge compressor, a blinking light) reads its true average instead of whatever it happened to be doing at that moment.
- **Current is averaged too.** The chip measures current and voltage on the same pin, one at a time. The component measures voltage once at the start of each update interval and spends the rest of the interval on current. Voltage is reported as soon as it is measured; current is reported as the average over the interval.
- **Optional early publish.** Big power changes can be reported within about a second instead of waiting for the next update interval (see below).
- **A clean drop to 0.** When a load turns off, the chip stops sending pulses. The component reports a falling upper limit on the power while it waits, then 0 once no pulse has arrived for `timeout`. It never reports 0 before then, and a stray pulse every few seconds stays 0.
- **An optional Average Power sensor** for energy tracking (see below).
- **No `change_mode_every`, `initial_mode`, or `energy` options.** The component switches modes itself as described above. For energy, use [total_daily_energy](https://esphome.io/components/sensor/total_daily_energy/) with the Average Power sensor.

### Installation

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/KaufHA/common
    components: [ kauf_hlw8012 ]
    refresh: always
```

### Configuration

The pins, `model`, `current_resistor`, `voltage_divider`, sensors, and `update_interval` work the same as the stock hlw8012 component, so start from your device's existing stock config. If your device needs `inverted: true` on `sel_pin` with the stock component (or voltage and current come out swapped), it needs it here too. Calibration works the same way, either by setting `current_resistor`/`voltage_divider` or with `calibrate_linear`/`multiply` filters on each sensor.

```yaml
sensor:
  - platform: kauf_hlw8012
    id: hlw_main
    sel_pin:
      number: GPIO12
      inverted: true
    cf_pin: GPIO5
    cf1_pin: GPIO14
    current:
      name: "Current"
    voltage:
      name: "Voltage"
    power:
      name: "Power"
      id: power_w
    average_power:
      id: power_avg
    update_interval: 10s
    early_publish_percent: 25
    early_publish_absolute: 1.0

  - platform: total_daily_energy
    name: "Total Daily Energy"
    power_id: power_avg
```

Additional options:

- **average_power** (*Optional*, [Sensor](https://esphome.io/components/sensor/)): The average power over each update interval, counted from whole pulses. It is reported once per update interval and is never early-published. It usually matches Power, but it counts every pulse exactly once across reports, which is what energy needs, so point `total_daily_energy` at this sensor instead of Power. It can be `internal: true` if you don't want it in Home Assistant. Give it the same calibration filters as Power.
- **timeout** (*Optional*, Time): How long to wait for a pulse from the chip before reporting 0. Defaults to `3s`. The lowest power the component can report is about one pulse per `timeout`; raise it if your device reads 0 for small loads it should be measuring.
- **early_publish_percent** (*Optional*, float): Report a power change early if it is larger than this percentage of the last reported power. Setting this or `early_publish_absolute` turns early publish on.
- **early_publish_absolute** (*Optional*, float): Report a power change early only if it is at least this large. When both are set, a change must exceed the larger of the two thresholds, so this works as a floor that keeps small loads from chattering.
- **early_publish_percent_min_power** (*Optional*, float): Only used when `early_publish_absolute` isn't set. Percentage changes are ignored while both the last reported power and the new power are below this. Defaults to `0.5`.
- **debug** (*Optional*, boolean): Log every measurement and early-publish decision. Defaults to `false`; the logging isn't compiled in unless this is set.

Early-publish thresholds are compared to the component's own readings, **before** sensor filters. If you calibrate with `current_resistor`/`voltage_divider`, those readings are in watts. If you calibrate with filters, set the thresholds in the unfiltered units; `debug: true` logs the unfiltered values.

### Early publish

Early publish is off unless `early_publish_percent` or `early_publish_absolute` is set. When it is on:

- A change is reported only after several measurements in a row agree on it (3 measurements over at least 400 ms, by default), so a brief spike or dip is not reported. Changes are typically reported within 1 to 1.5 seconds.
- At most one early report is sent per second.
- An early report sends the most recent measurement rather than an average. So does the next regular report after it, so that the old load doesn't pull the average back toward the previous value.
- After an early report, the next one waits until a full update interval passes without a change large enough to report. A load that keeps switching on and off then gets averages at the update interval instead of a report for every switch.
- A load turning off is confirmed differently, since there are no pulses left to measure. Once no pulse has arrived for well over the recent pulse spacing, the power can be at most one pulse per time since the last pulse. After that has held for `confirm_time`, this upper limit is reported once, usually well under a second after the load turned off. Then 0 is reported as soon as `timeout` passes.

Early publish can be turned on and off at runtime from a lambda, for example from a template switch:

```yaml
switch:
  - platform: template
    name: "Early Publish"
    optimistic: true
    restore_mode: RESTORE_DEFAULT_ON
    on_turn_on:
      - lambda: id(hlw_main).enable_early_publish();
    on_turn_off:
      - lambda: id(hlw_main).disable_early_publish();
```

With early publish off, Power, Current, and Average Power are reported only at the update interval.

The following options tune early publish. The defaults are shown; most devices won't need them.

```yaml
    sample_interval: 200ms            # minimum length of one measurement
    confirm_samples: 3                # measurements that must agree before an early report
    confirm_time: 400ms               # minimum time those measurements must cover
    confirm_tolerance: 15             # how closely (%) they must agree
    early_publish_min_interval: 1s    # minimum time between reports
    cf1_settle: 20ms                  # time ignored after switching between current and voltage
```

Lowering `confirm_samples`/`confirm_time` reports changes faster, but a brief spike or dip is more likely to get reported.

## ESP8266_PWM (Custom Behavior)

The `esp8266_pwm` component in this repository includes KAUF-specific enhancements for ESP8266 RGBWW bulbs.

### What is custom

- Optional phase-locked PWM startup behavior for synchronized white channels.
- Optional adaptive phase hinting for warm-white startup based on recent CT state.
- Optional fixed phase mode (no adaptive updates).
- Additional diagnostics around phase selection and overlap.

### Enablement

These behaviors are compile-time features used by KAUF bulb firmware and are not intended as a generic drop-in API extension for all projects.

Relevant compile-time defines used by this component include:

- `KAUF_ESP8266_PHASE_LOCKED_PWM`
- `KAUF_ESP8266_PWM_SERVO_COMPAT` (optional servo workaround path)

### Quantization mode (`quantize`)

The component supports per-output duty quantization policy:

- `quantize: none` (default): round to nearest PWM tick (existing behavior).
- `quantize: up`: always round up to the next PWM tick.
- `quantize: down`: always round down to the previous PWM tick.

Quantization is applied in the PWM driver at duty-tick conversion time, after output scaling, so it reflects actual
hardware resolution.

Example:

```yaml
output:
  - platform: esp8266_pwm
    id: pwm_cw
    pin: GPIO12
    frequency: 125 Hz
    quantize: up
```

Two-channel alignment example (channel `pwm_b` follows `pwm_a` with a phase offset):

```yaml
output:
  - platform: esp8266_pwm
    id: pwm_a
    pin: GPIO12
    frequency: 125 Hz
    quantize: up

  - platform: esp8266_pwm
    id: pwm_b
    pin: GPIO13
    frequency: 125 Hz
    quantize: up
    align_pin: pwm_a
    phase_offset: 0.25
```

### Fixed vs Adaptive phase behavior

- **Fixed phase mode**:
  - If `phase_offset` is configured, that channel stays at a fixed phase relative to the `align_pin` channel.


- **Adaptive phase mode**:
  - Phase can be updated from runtime hints.
  - Runtime hints are provided by higher-level light logic before an aligned channel starts PWM
    (for example using `prepare_startup_phase(...)` in custom light code).
  - Why this is useful:
    - On startup/restart of the aligned channel, using only the instantaneous duty snapshot can pick a
      suboptimal phase.
    - A hint allows selecting a better startup phase based on intended target state (for example a CT target
      at the end of a transition), which can reduce overlap spikes and improve visual smoothness.
  - Practical guidance:
    - Use hints when your two channels represent complementary outputs (for example dual-white or other paired channels)
      and startup transients matter.
    - If you do not provide hints, adaptive mode still works; it will estimate phase from observed duty values.
  - Startup log line is emitted for aligned-channel startup:
    - `Aligned startup GPIO...`
  - Stable-phase diagnostic logs may be emitted, showing overlap percentage at current values
    - `Phase saved GPIO...`


### Notes

- This customization is primarily for ESP8266 Kauf RGBWW bulb hardware behavior and transition quality.
- If you import this component externally, ensure your firmware/config expectations match these custom semantics.

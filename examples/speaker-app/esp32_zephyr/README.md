# Matter Speaker on ESP32-S31 (Zephyr)

This example is a Matter Speaker for the ESP32-S31-Korvo-1 under Zephyr. The
board joins a Matter fabric over BLE and Wi-Fi, and then plays audio from a
phone or a computer over Bluetooth Classic (A2DP sink, SBC codec) on its
speakers. The Matter On/Off and Level Control clusters of the Speaker endpoint
mute the output and set the volume.

The example builds its Matter data model in code. It has no ZAP file and no
generated cluster code, and it does not use sources of another example.

The ESP32-S31 support in Zephyr is not merged completely yet. This example
builds against two open pull requests and two patches, so it is a preview and
not a release.

## Features

-   Matter commissioning over BLE and Wi-Fi
-   Bluetooth Classic discovery, pairing and A2DP audio (SBC, 44.1 kHz)
-   Playback through the ES8389 codec and the speaker amplifiers of the board
-   Mute and volume control from Matter
-   Factory reset with the BOOT button

## Hardware

-   ESP32-S31-Korvo-1 with its speakers connected
-   USB cable to the serial port of the board

The Zephyr board is `esp32s31_function_coreboard`. The overlay
`boards/esp32s31_korvo_1.overlay` changes the audio pins and the codec to those
of the ESP32-S31-Korvo-1.

## Files

| File                                              | Purpose                                                               |
| ------------------------------------------------- | --------------------------------------------------------------------- |
| `prj.conf`                                        | Matter, Wi-Fi, Bluetooth, audio and memory configuration              |
| `boards/esp32s31_korvo_1.overlay`                 | I2C, I2S and amplifier pins and the ES8389 codec of the Korvo-1       |
| `patches/zephyr-i2s-esp32-apll.patch`             | Zephyr: audio PLL as the clock source of the I2S driver               |
| `patches/hal-espressif-esp32s31-apll-power.patch` | `hal_espressif`: power-up of the audio PLL on the ESP32-S31           |
| `main/AppTask.cpp`                                | Starts the Matter stack and registers the two endpoints               |
| `main/RootNode.cpp`                               | Endpoint 0: the clusters of every Matter node, and the Wi-Fi clusters |
| `main/Speaker.cpp`                                | Endpoint 1: Speaker device type with On/Off and Level Control         |
| `main/A2dpSink.c`                                 | A2DP sink, SBC decoding, I2S playback and codec volume                |
| `main/Es8389.c`                                   | Playback driver for the ES8389 codec                                  |
| `main/DeviceEndpoint.cpp`                         | Common part of an endpoint: device types and the Descriptor cluster   |
| `main/FactoryResetButton.cpp`                     | BOOT button held for 5 seconds resets the node to factory state       |

## Versions

| Component       | Source                                                               | Commit         |
| --------------- | -------------------------------------------------------------------- | -------------- |
| `zephyr`        | [#125547](https://github.com/zephyrproject-rtos/zephyr/pull/125547)  | `ee7307433e3e` |
| `hal_espressif` | [#696](https://github.com/zephyrproject-rtos/hal_espressif/pull/696) | `ef39d22cfd10` |
| Toolchain       | Zephyr SDK 1.0.1 (`riscv64-zephyr-elf`)                              |                |
| Flasher         | esptool 5.6.0                                                        |                |

Both pull requests can change. If a patch does not apply or a build fails on a
newer revision, check out the commits above.

## Setup

Prerequisites:

-   A Matter build environment for this repository, see
    `docs/guides/BUILDING.md`.
-   Zephyr SDK 1.0.1 or newer with the `riscv64-zephyr-elf` toolchain.
-   Python 3.12 or newer.

The commands below use these two locations. Change them to match your machine.

```shell
export CHIP=~/connectedhomeip
export ZEPHYR_WORKSPACE=~/zephyr-esp32s31
```

Create the Zephyr workspace from the pull request:

```shell
mkdir -p "$ZEPHYR_WORKSPACE" && cd "$ZEPHYR_WORKSPACE"
python3 -m venv .venv
source .venv/bin/activate
pip install west

west init -m https://github.com/zephyrproject-rtos/zephyr .
git -C zephyr fetch origin pull/125547/head
git -C zephyr checkout -b esp32s31 FETCH_HEAD
west update
west blobs fetch hal_espressif
west packages pip --install
pip install -r "$CHIP/scripts/setup/requirements.build.txt" \
            -r "$CHIP/scripts/setup/requirements.zephyr.txt"
```

The manifest of the Zephyr pull request selects the matching `hal_espressif`
pull request, so `west update` fetches it.

`west update` downloads every Zephyr module. To download only what this build
needs, run this before `west update`:

```shell
west config manifest.project-filter -- "-.*,+hal_espressif,+mbedtls,+tf-psa-crypto,+mcuboot,+openthread,+hostap,+picolibc,+zcbor,+cmsis_6,+libsbc"
```

Apply the two patches of this example:

```shell
git -C "$ZEPHYR_WORKSPACE/zephyr" apply \
    "$CHIP/examples/speaker-app/esp32_zephyr/patches/zephyr-i2s-esp32-apll.patch"
git -C "$ZEPHYR_WORKSPACE/modules/hal/espressif" apply \
    "$CHIP/examples/speaker-app/esp32_zephyr/patches/hal-espressif-esp32s31-apll-power.patch"
```

The codec of the board has no master clock input and makes its clocks from the
I2S bit clock. The patches let the I2S driver use the audio PLL, which gives a
bit clock without jitter. Without them the build stops, because `prj.conf`
selects the option that the first patch adds.

## Building

In every new terminal, activate the Matter environment first and then the
Zephyr environment:

```shell
cd "$CHIP"
source scripts/activate.sh
source "$ZEPHYR_WORKSPACE/.venv/bin/activate"
source "$ZEPHYR_WORKSPACE/zephyr/zephyr-env.sh"
export ZEPHYR_SDK_INSTALL_DIR=~/zephyr-sdk-1.0.1
```

Build:

```shell
west build -p always -b esp32s31_function_coreboard/esp32s31/hpcore \
    -d out/esp32-zephyr-speaker examples/speaker-app/esp32_zephyr \
    -- -DEXTRA_DTC_OVERLAY_FILE=boards/esp32s31_korvo_1.overlay
```

## Flashing and monitoring

```shell
export PORT=/dev/ttyUSB0        # macOS: /dev/cu.usbserial-*

west flash -d out/esp32-zephyr-speaker --no-rebuild --esp-device $PORT
cd out/esp32-zephyr-speaker && west espressif monitor -p $PORT
```

Add `--erase` to the flash command when the board holds the data of another
application or of an earlier commissioning.

## Using the speaker

### 1. Commission

The commissioner and the board must be on the same Wi-Fi network. Build
chip-tool for the host if needed, for example
`./scripts/build/build_examples.py --target linux-x64-chip-tool build`.

```shell
chip-tool pairing ble-wifi 1 <SSID> <PASSWORD> 20202021 3840
```

After commissioning, and on every later boot, the log shows:

```
a2dp_sink: A2DP sink discoverable as "Matter Speaker"
```

### 2. Play audio

Pair a phone or a computer with "Matter Speaker" and play audio. The sound
comes from the speakers of the board, and the log shows a report every 5
seconds:

```
a2dp_sink: A2DP connected
a2dp_sink: A2DP stream configured: 44100 Hz, 2 channel(s)
a2dp_sink: A2DP stream started
a2dp_sink: A2DP audio: 247 packets, 143754 bytes in 5006 ms, volume 200
a2dp_sink: A2DP playback: 1729 frames played, 0 dropped, 0 silence blocks, 0 underruns, 0 output restarts (last error 0), codec ok
```

| Value            | Meaning                                                             |
| ---------------- | ------------------------------------------------------------------- |
| `packets`        | About 190 to 250 in 5 seconds, set by the source's packet size      |
| `frames played`  | About 1730 in 5 seconds is continuous playback                      |
| `dropped`        | Frames that arrived faster than the board could play them           |
| `silence blocks` | Silence played while the board waited for audio                     |
| `underruns`      | Times the board ran out of audio; each one is a short gap           |
| `codec`          | `ok` when the codec accepted its configuration                      |

The loudness depends on the media volume of the audio source and on the Matter
level of the speaker. Set both when the sound is too quiet.

### 3. Control from Matter

The Speaker is endpoint 1. On/Off mutes the output. Level Control sets the
volume: level 254 is full volume and level 1 is 48 dB below it. The level
after the first boot is 100.

```shell
chip-tool onoff on 1 1
chip-tool levelcontrol move-to-level 200 0 0 0 1 1
chip-tool onoff off 1 1
```

Each command logs `Speaker: volume ...`, and the `volume` value of the
`A2DP audio` line follows.

### 4. Factory reset

Hold the BOOT button for 5 seconds and release it. The node forgets its fabric
and Wi-Fi network and can be commissioned again.

## Data model

| Endpoint | Device type | Clusters                                                                                                                                                                                                                                           |
| -------- | ----------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | Root Node   | Descriptor, Basic Information, General Commissioning, Administrator Commissioning, General Diagnostics, Software Diagnostics, Group Key Management, Access Control, Operational Credentials, Network Commissioning (Wi-Fi), Wi-Fi Network Diagnostics |
| 1        | Speaker     | Descriptor, On/Off (mute), Level Control (volume)                                                                                                                                                                                                  |

`main/AppTask.cpp` creates the two endpoints. To add a cluster to the Speaker,
add it in `Speaker::Register` and remove it in `Speaker::Unregister`.

The example uses the test device attestation credentials and the test setup
code of the SDK (`main/include/CHIPProjectConfig.h`). A product replaces them.

## Known limitations

-   **Short gaps in the audio are possible.** Wi-Fi and Bluetooth share one
    radio. When the media packets arrive late, the board plays silence until
    it has audio again. The `underruns` value of the log counts these gaps.
-   **Pairing keys are not stored.** After a board reset, remove ("Forget")
    the device on the audio source and pair again.
-   **One audio source at a time**, with the SBC codec only.
-   **Playback only.** The microphone path of the codec is not used.
-   **ESP32-S31-Korvo-1 only.** Sound was verified on this board. The build
    without the overlay targets the ES8311 codec of the
    ESP32-S31-Function-CoreBoard and was not verified.
-   **Factory reset was not verified on hardware.**
-   **Not upstream.** The Zephyr and `hal_espressif` pull requests are open and
    can change, and the two patches are not part of them.

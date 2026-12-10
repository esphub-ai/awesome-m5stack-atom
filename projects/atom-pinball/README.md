# Atom Neon Pinball

Dual-hand 60 FPS arcade pinball firmware for **M5Stack AtomS3 / AtomS3R** mounted on the **M5Stack Atom JoyStick** dual-joystick controller base, built with **M5GFX** and **EspHub SDK**.

## Hardware
- **Boards**: `m5stack/atoms3` (Atom JoyStick) and `m5stack/atoms3r` (Atom JoyStick v1.1, auto-detects ST7735 / GC9107 display + LP5562 backlight via M5GFX)
- **Atom JoyStick Base (STM32F030F4P6 @ I2C `0x59`)**: `I2C_NUM_0` (`SDA=GPIO38`, `SCL=GPIO39`, 400 kHz)
- **Passive Buzzer**: `GPIO5` (LEDC PWM sound effects)
- **2× WS2812C RGB LEDs**: `GPIO6` (RMT `led_strip`, synced left/right hit flashes and multiball rainbow)
- **Screen Button**: `GPIO41` (mute toggle; hold on boot to enter EspHub Bootloader)

## Dual-Hand Controls
- **Left Hand**: Left button / Left stick click / Left stick Y = **Left Flipper**; Left stick X flick = **Table Nudge** (with TILT protection)
- **Right Hand**: Right button / Right stick click / Right stick Y = **Right Flipper**; pull Right stick (or hold Right button) while ball is in the shooter lane = **Analog Spring Plunger**
- **Hold Both Stick Clicks (0.6s)**: Flip screen 180° and swap L/R controls (persisted in NVS)
- **Short Press Screen Button**: Toggle buzzer sound on/off
- **Hold L + R + Screen Button (2.5s)** or **Hold Screen Button at Boot**: Return to EspHub Bootloader
- **EspHub CLI (`pinball`)**: `pinball` (inspect score, best, balls, raw joystick ADC and battery mV), `pinball rotate`, `pinball reset-best`

# Manneken Piss 4.0 - Interactive Mechatronic Cocktail Art Installation

> "Finally, public cocktail urination as a service."

Interactive exhibit of "Le Petit Julien" ("Manneken Pis"), urinating drinks.

Everything is better with automation included, or so, they say. But, is it? Manneken Pis traces back to a statue erected in 1388, which "urinated beer or wine for special occations" ([source](https://de.wikipedia.org/wiki/Manneken_Pis)). Sometimes called a "drollery", the depiction of a naked, urinating boy was considered relatively common between the 15th and 18th centuries.

Created by Christian Schüler, [christianschueler.at/works](https://christianschueler.at/works/)

![pissed off project on display during exhibition: statue on wooden box.](manneken-piss-4.0_square_1080p.jpg)

## Recent Exhibitions
* [Roboexotica 2026](https://roboexotica.at/?exhibition2026): [Photos of exhibition](https://www.esel.at/de/album/roboexotica-2026--035F4OV1aIepB5reDM9QMW) by Joanna "Ozelot" Pianka ([eSeL](https://www.esel.at/))
* [Roboexotica Delft](https://delftonline.com/2026/10/28/roboexotica-delft-the-social-hub-6-7-november-2026/) as part of [Delft Innovation Festival](https://www.indelft.nl/nl/delft-innovation-festival) 2026
* [Celebrating 25 years of Museumsquartier Wien](https://www.mqw.at/de/programm/tracing-artistic-presence/roboexotica/20260610-1800/) with [Monochrom Art Group](http://monochrom.at/)
* [Resilient Glitches](https://schaumbad.mur.at/event/resilient-glitches-hypernoma/) Graz 2026
* [Roboexotica 2025](https://roboexotica.at/?exhibition2025): [Photos of exhibition](https://www.esel.at/de/album/roboexotica-2025--031s2bxzYJqxJ13hXJkv2q) by Joanna "Ozelot" Pianka ([eSeL](https://www.esel.at/))

The statue is made of plaster, sized 2/3 of the original. It features a liquid
pumping system, a digital scale and a coin acceptor to donate coins. It is controlled by a ESP-32 and C code.

## Technical brief
```
Plaster cast in a 1.5 mm PLA 3D-printed mold, 6 mm plywood box, 8 mm aluminum tube,
2.5 mm silicone rubber hose, ESP32-S3 microcontroller, 577 lines of C code, LM2596
DC-DC voltage converter, 1 kg load cell with strain gauge, HX711 24-bit A/D converter,
DG600F coin acceptor, 12 V peristaltic pump with controller board, 1-channel relay,
PLA 3D-printed weighing pan, 10 L water canister.
```

![pissed off project on display during exhibition: statue on wooden box.](pissed-off-render_photo.jpg)

## Pissed Off ESP32-S3 Code

See /esp-32-s3 subfolder for microcontroller source code.

This ESP-32 code controls the following hardware:

- load cell
- peristaltic pump
- coin acceptor

### Installation Linux and Windows/WSL

- install ESP-IDF on either Windows or Linux: https://docs.espressif.com/projects/esp-idf/en/stable/esp32/get-started/linux-macos-setup-legacy.html
- for debugging: ```sudo cp "$OPENOCD_SCRIPTS/../contrib/60-openocd.rules" /etc/udev/rules.d/```
- inside esp-32-s3/ folder: setup esp-idf environment, build, flash, monitor

```
. $HOME/esp/esp-idf/export.sh
idf.py build
idf.py flash
idf.py monitor
```
-> quit monitor user Ctrl-] or Strg-Alt Gr-9 (german keyboard)

### Loop - wait for donation and cup, then dispense a cocktail; repeat

- count coins, measure load
- INSERT_COIN: when coins reach price for a defined duration AND load = empty cup:
  - set drink size based on donation (hint: does only work if donating first, then placing cup)
  - switch on peristaltic pump
  - state -> DISPENSING
- DISPENSING: 
  - measure dispensed
  - when load = full cup OR timeout (empty supply) OR load = 0 (someone took cup or cup fell):
    - switch off peristaltic pump
    - state -> TAKE_CUP or INSERT_COIN if someone took the cup
- TAKE_CUP: when load = empty:
    - reset coins (only here when full cocktail has been dispensed, otherwise credits remain valid)
    - tare
    - state -> INSERT_COIN

### Settings Portal

- connect to "Manneken Piss 4.0" WIFI using passwort generated automatically by ESP32 and only shown in debug monitor
- see currently selected drink size, required coins, minimum cup weight and dispensing timeout and modify values, view live log

### Connect to ESP32 on Windows/WSL

powershell:
```
usbipd list
usbipd attach --wsl --auto-attach --busid 10-2
```

wsl:
```
ls /dev
```
look for ttyACM0 (on my machine) and set in esp-idf config
  
## 3D CAD

Files in STL format sit in /3d_cad and have been created in OnShape. The mold is split in half and then again split in 4 
parts for printing. Cup holder can be printed as single piece. Coin box and its holder also print as single pieces. I used
standard PLA for printing. Slicing has been done in CURA.

## Updates

### 2027-01
- designed, 3D-printed and mounted new coin box
- add sticker on coin acceptor
- settings portal: change drink size, donation, minimum cup weight and dispensing timeout by phone via WLAN captive portal; settings survive restarts
- persistent statistics: drinks and donations are stored per start in NVS; the latest starts and the overall total are printed at startup
- show donation progress after each coin
- single configurable drink size and donation instead of small/large drinks
- designed and added latest 3D CAD models: coin box, coin box holder, connector, cup holder

### 2026-12
- add internal splash cover to make Julien peeing less onto the ESP32
- designed and 3D-printed new cup holder with more robust mounting screws
- better cable management to reduce wrong readings on the HX711 due to electromagnetic stray values
- re-teached coin acceptor
- mounted loose HX711 chip again, i.e. hot-glued it
- fixed loose cable at ESP32
- more reliable load cell: delayed start, double tare, 500 ms timeouts, keeps the last value on read errors
- reset donated coins when the cup is removed while dispensing
- upgrade to latest ESP-IDF

### 2026-02
- fixed "relay not working". reason: relay power 3.3 V too low. solution: raised overall voltage from 3.3 V to 5.0 V via the DC-DC converter. switched esp-32 power connector from 3.3 V pin to 5V pin.

(c) 2025-2027, Christian Schüler, hello@christianschueler.at

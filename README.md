# Capcom Arcade Emulator

Emulates the Capcom CPS-1, CPS-2 and ZN-2 arcade boards. Written in C++20 with SDL2.

## Build and run

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
./build/src/frontend/capcom_arcade_emu --game "path/to/ghouls.zip"
```

ROM sets are not included. Use `--roms <folder>` instead of `--game` to choose a game from a
menu, and `--help` to see all the options.

## Controls

### Gamepad

Each player can use a gamepad. Buttons are named by their label.

| Gamepad | Arcade control | Most action games | Six-button fighting games |
|---|---|---|---|
| D-pad or left stick | Joystick | Move | Move |
| **Y** | Button 1 | **Shoot / attack** | Light punch |
| **B** | Button 2 | **Jump** | Medium punch |
| R1 | Button 3 | | Heavy punch |
| X | Button 4 | | Light kick |
| A | Button 5 | | Medium kick |
| R2 | Button 6 | | Heavy kick |
| Start or + | Start | | |
| Back, Select or - | Insert coin | | |

In the game menu, A, Y or Start launches the selected game.

### Keyboard

Keys are given by their position on a US keyboard. On a French AZERTY keyboard, for example,
the key at the position of A is Q.

| Arcade control | Player 1 | Player 2 |
|---|---|---|
| Joystick | Arrows | I (up), K (down), J (left), L (right) |
| Buttons 1, 2, 3 | A, S, D | Keypad 4, 5, 6 |
| Buttons 4, 5, 6 | Z, X, C | Keypad 1, 2, 3 |
| Start | 1 | 2 |
| Insert coin | 5 | 6 |

| Key | Action |
|---|---|
| F2 | Test menu of the arcade board |
| F3 | Reset |
| F11 | Full screen |
| 9 | Service button |
| Esc | Quit, or go back to the game menu |

Some games need 2 coins before they start.

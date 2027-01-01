# Capcom Multi-System Arcade Emulator (CPS-1 / CPS-2 / ZN-2)

## Stack Technique & Build
- **Langage :** C++20 strict (`-Wall -Wextra -Werror`).
- **Build System :** CMake 3.20+.
- **Frontend :** SDL2 (Vidéo, Audio, Input) + OpenGL/Vulkan uniquement pour le rendu 3D du ZN-2.
- **Tests :** GoogleTest ou Catch2 pour valider chaque instruction CPU isolément.

## Commandes usuelles
- **Configurer :** `cmake -B build -DCMAKE_BUILD_TYPE=Debug`
- **Compiler :** `cmake --build build -j$(nproc)`
- **Tester :** `ctest --test-dir build --output-on-failure`

## Architecture du projet
Le projet sépare strictement le frontend SDL des cœurs d'émulation :
- `src/frontend/` : Gestion fenêtre SDL, boucle principale (60 Hz / 59.63 Hz CPS), audio ring-buffer, mapping entrées.
- `src/common/` : Interfaces abstraites (`IMachine`, `ICpu`, `IBus`), chargeur de ROMs (format MAME zip/sets), utilitaires bit-manipulation.
- `src/cpu/` : Cœurs processeurs réutilisables (`m68k`, `z80`, `mips_r3000a`).
- `src/machines/cps1/` : Carte mère CPS-1 (M68K + Z80 + YM2151 + OKI6295 + PPU 2D).
- `src/machines/cps2/` : Extension CPS-2 (Décryptage Kabuki/XOR, QSound DSP, PPU étendu).
- `src/machines/zn2/` : Architecture Sony ZN-2 (MIPS R3000A, GTE, GPU PS1 3D, SPU).

## Règles de développement pour Claude
1. **Un composant à la fois :** Ne jamais implémenter un système entier d'un coup. Toujours isoler CPU, Bus, Vidéo et Audio.
2. **Déterminisme :** Aucune variable globale mutable. Tout l'état d'une machine doit tenir dans sa classe pour supporter les Save States.
3. **Vérification :** Après toute modification, compiler et lancer `ctest` avant de conclure.
4. **Skills disponibles :** Utilise `/cpu-core-dev`, `/cps-hardware` ou `/zn2-hardware` selon le sous-système sur lequel nous travaillons.

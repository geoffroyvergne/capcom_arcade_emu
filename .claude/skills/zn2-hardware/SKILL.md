---
name: zn2-hardware
description: Implémentation matérielle de la carte arcade Capcom ZN-2 (architecture basée sur Sony PlayStation / PS1).
---

# Architecture Capcom ZN-2 (Base PS1)

Lorsque tu travailles dans `src/machines/zn2/` :

1. **Processeur & Coprocesseur 3D :**
   - Réutiliser le cœur **MIPS R3000A** cadencé à 33.8688 MHz (ou fréquence ZN-2 spécifique).
   - Implémenter le **GTE (Geometry Transformation Engine - Coprocesseur 2)** en virgule fixe pour les transformations matricielles 3D et calculs d'éclairage.

2. **Rendu Graphique (GPU PS1) :**
   - Émuler la VRAM de 1 Mo (1024x512 en 16 bits) contenant le framebuffer affiché, les pages de textures (TPAGE) et les CLUT (palettes).
   - Implémenter les commandes GP0 (primitifs polygones plats/Gouraud, texturés, sprites, lignes) et GP1 (contrôle d'affichage).
   - Utiliser **OpenGL** via le contexte SDL pour l'accélération matérielle tout en conservant un rendu fidèle de la VRAM.

3. **Audio & I/O Arcade :**
   - Implémenter la **SPU** (24 canaux ADPCM avec réverbération) mixée dans le flux audio SDL.
   - Mapper les entrées JAMMA (boutons arcade, monnayeurs, DIP switches) sur les registres I/O spécifiques à la carte mère ZN-2.

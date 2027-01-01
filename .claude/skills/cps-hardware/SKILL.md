---
name: cps-hardware
description: Implémentation matérielle du Capcom CP System (CPS-1) et CP System 2 (CPS-2), incluant PPU 2D, décryptage et audio.
---

# Architecture Capcom CPS-1 & CPS-2

Lorsque tu travailles dans `src/machines/cps1/` ou `src/machines/cps2/` :

1. **Vidéo (PPU 2D - Résolution 384x224) :**
   - Rendu par scanline ou par frame complète dans un framebuffer RGBA8888 envoyé à SDL.
   - Gérer les 3 plans de scrolling (`Scroll 1` 8x8, `Scroll 2` 16x16, `Scroll 3` 32x32), la couche `Object` (sprites 16x16) et la table de priorité des calques (CPS-A / CPS-B registers).
   - **CPS-2 uniquement :** Ajouter le support du défilement par ligne (row scroll), des palettes étendues et des priorités par sprite.

2. **Audio & Synchronisation :**
   - **CPS-1 :** Le Z80 pilote le synthétiseur FM **YM2151** et le lecteur ADPCM **OKI MSM6295**. Synchroniser l'exécution du Z80 avec le M68K via des latches de communication.
   - **CPS-2 :** Implémenter l'émulation du DSP **QSound** (16 canaux PCM + effets spatiaux) cadencé à 4 MHz.

3. **Sécurité & ROMs :**
   - **CPS-2 :** Appliquer le décryptage XOR (tables de clés type MAME) au chargement des ROMs programme avant l'exécution du M68000.

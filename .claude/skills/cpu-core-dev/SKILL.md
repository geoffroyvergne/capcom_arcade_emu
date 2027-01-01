---
name: cpu-core-dev
description: Développement, débogage et tests unitaires des cœurs processeurs (Motorola 68000, Zilog Z80, MIPS R3000A).
---

# Développement de Cœur CPU

Lorsque tu travailles sur un processeur dans `src/cpu/` :

1. **Architecture :**
   - Implémente une table de décodage d'opcodes (lookup table de pointeurs de fonctions ou switch optimisé) plutôt qu'une cascade de `if/else`.
   - Chaque instruction doit retourner le nombre exact de cycles horloge consommés.
   - Sépare clairement les registres internes dans une structure `Registers` facilement inspectable.

2. **Gestion des interruptions et exceptions :**
   - **M68000 :** Gérer les niveaux IPL (1 à 7), notamment VBlank et interruptions sonores.
   - **Z80 :** Gérer NMI, INT (modes 0, 1, 2) et le rafraîchissement mémoire.
   - **MIPS R3000A :** Gérer le Coprocesseur 0 (CP0), les délais de branchement (branch delay slots) et le cache d'instructions.

3. **Validation obligatoire :**
   - Crée systématiquement un test unitaire dans `tests/cpu/` vérifiant les flags (Z, N, C, V), le pointeur de pile (SP) et le compteur ordinal (PC) après exécution.

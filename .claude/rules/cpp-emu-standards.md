---
paths:
  - "src/**/*.cpp"
  - "src/**/*.hpp"
---

# Standards C++ pour l'émulation

- **Types entiers :** Utiliser exclusivement `<cstdint>` (`uint8_t`, `uint16_t`, `uint32_t`, `int32_t`). Interdiction d'utiliser `int` ou `long` pour des registres ou adresses mémoire.
- **Endianness :** Expliciter systématiquement les conversions Big-Endian (M68000) et Little-Endian (Z80, MIPS R3000A).
- **Performance :** Éviter les allocations dynamiques (`new`, `std::vector::push_back`) dans la boucle d'exécution frame/cycle (`step()`). Pré-allouer tous les buffers (VRAM, RAM, Framebuffer).
- **Logs :** Utiliser une macro de log désactivable à la compilation pour le traçage des instructions CPU et accès registres I/O.

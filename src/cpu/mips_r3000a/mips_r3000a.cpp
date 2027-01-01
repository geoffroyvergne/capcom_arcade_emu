#include "cpu/mips_r3000a/mips_r3000a.hpp"

namespace emu {
namespace {

constexpr uint32_t kResetVector = 0xBFC00000;
constexpr uint32_t kUncachedStart = 0xA0000000;
constexpr uint32_t kCacheControlAddress = 0xFFFE0130;

constexpr uint32_t physicalAddress(uint32_t address) {
    const bool isMirrored = address >= 0x80000000 && address < 0xC0000000;
    return isMirrored ? address & 0x1FFFFFFF : address;
}

constexpr uint32_t tagOf(uint32_t physical) { return physical & 0xFFFFF000; }
constexpr uint32_t wordIndex(uint32_t address) { return (address >> 2) & 3; }

// Mask of the low `size` bytes of a word.
constexpr uint32_t sizeMask(uint32_t size) { return 0xFFFFFFFFU >> (32 - size * 8); }
// Position in its word (little-endian) of the byte at `address`.
constexpr uint32_t bitOffset(uint32_t address) { return (address & 3) * 8; }

} // namespace

// --- State ---

void R3000A::reset() {
    const auto gpr = regs_.gpr;
    regs_ = {};
    regs_.gpr = gpr;
    regs_.pc = kResetVector;
    regs_.status = kBootVectors;
    setInterruptLevel(hasInterrupt_ ? 1 : 0);
    cacheControl_ = 0;
    cache_.fill({});
    multiplierBusy_ = 0;
    coprocessor2Busy_ = 0;
}

void R3000A::setInterruptLevel(uint32_t level) {
    hasInterrupt_ = level != 0;
    regs_.cause &= ~kHardwareInterrupt;
    if (hasInterrupt_) {
        regs_.cause |= kHardwareInterrupt;
    }
}

void R3000A::setRegisters(const Registers& registers) {
    regs_ = registers;
    regs_.gpr[0] = 0;
    setInterruptLevel(hasInterrupt_ ? 1 : 0);
}

// --- Instruction fetches ---

bool R3000A::fetch(uint32_t address, uint32_t& opcode) {
    const uint32_t physical = physicalAddress(address);
    if (address >= kUncachedStart || (cacheControl_ & kCacheEnable) == 0) {
        hasBusError_ = false;
        opcode = bus_.fetch32(physical);
        return !hasBusError_;
    }
    CacheLine& line = lineAt(physical);
    const uint32_t word = wordIndex(physical);
    const bool isHit = line.tag == tagOf(physical) && ((line.valid >> word) & 1) != 0;
    if (!isHit && !refill(line, physical)) {
        return false;
    }
    opcode = line.words[word];
    return true;
}

// Reads from the missing word to the end of the line.
bool R3000A::refill(CacheLine& line, uint32_t physical) {
    if (line.tag != tagOf(physical)) {
        line.tag = tagOf(physical);
        line.valid = 0;
    }
    const uint32_t first = wordIndex(physical);
    const bool isShort = first == 0 && (cacheControl_ & kCacheFourWords) == 0;
    const uint32_t end = isShort ? 2 : kWordsPerLine;
    for (uint32_t word = first; word < end; ++word) {
        hasBusError_ = false;
        const uint32_t value = bus_.fetch32((physical & ~0xFU) + word * 4);
        if (hasBusError_) {
            return word != first; // only matters if the CPU gets there
        }
        line.words[word] = value;
        line.valid |= 1U << word;
    }
    return true;
}

// --- Data accesses ---

uint32_t R3000A::load(uint32_t address, uint32_t size) {
    hasBusError_ = false;
    if ((regs_.status & kIsolateCache) != 0) {
        return (loadFromCache(address) >> bitOffset(address)) & sizeMask(size);
    }
    if ((address & ~3U) == kCacheControlAddress) {
        return (cacheControl_ >> bitOffset(address)) & sizeMask(size);
    }
    const uint32_t physical = physicalAddress(address);
    switch (size) {
    case 1: return bus_.read8(physical);
    case 2: return bus_.read16(physical);
    default: return bus_.read32(physical);
    }
}

void R3000A::store(uint32_t address, uint32_t size, uint32_t value) {
    hasBusError_ = false;
    const uint32_t mask = sizeMask(size) << bitOffset(address);
    if ((regs_.status & kIsolateCache) != 0) {
        storeToCache(address, mask, value << bitOffset(address));
        return;
    }
    if ((address & ~3U) == kCacheControlAddress) {
        constexpr uint32_t kAlwaysZero = (1U << 6) | (1U << 10);
        cacheControl_ = ((cacheControl_ & ~mask) | ((value << bitOffset(address)) & mask)) &
                        ~kAlwaysZero;
        return;
    }
    const uint32_t physical = physicalAddress(address);
    switch (size) {
    case 1: bus_.write8(physical, static_cast<uint8_t>(value)); break;
    case 2: bus_.write16(physical, static_cast<uint16_t>(value)); break;
    default: bus_.write32(physical, value); break;
    }
}

// While the cache is isolated, data accesses reach its tags or its words. This is how
// programs invalidate it.

uint32_t R3000A::loadFromCache(uint32_t address) const {
    const uint32_t physical = physicalAddress(address);
    const CacheLine& line = lineAt(physical);
    if ((cacheControl_ & kCacheTagTest) != 0) {
        return line.valid | (line.tag == tagOf(physical) ? 0x10U : 0U);
    }
    return line.words[wordIndex(physical)];
}

void R3000A::storeToCache(uint32_t address, uint32_t mask, uint32_t value) {
    if ((cacheControl_ & kCacheEnable) == 0) {
        return;
    }
    const uint32_t physical = physicalAddress(address);
    CacheLine& line = lineAt(physical);
    if ((cacheControl_ & kCacheTagTest) != 0) {
        line.tag = tagOf(physical);
        line.valid = value & 0xF;
    } else {
        uint32_t& word = line.words[wordIndex(physical)];
        word = (word & ~mask) | (value & mask);
    }
}

} // namespace emu

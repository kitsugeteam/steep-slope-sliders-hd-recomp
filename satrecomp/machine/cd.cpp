// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of satrecomp: https://github.com/tmcleroy/satrecomp
// The CD drive's host interface, as far as the games still use it. Files, movie data and CD music are mostly
// read by the port itself (games/<id>/src: the game's library routines replaced); what is left are the
// commands a CD library gives when it starts: status, table of contents, set-up of the buffer's filters,
// seeks; and data sectors read into the buffer and taken through the data port, for library code that has
// not been replaced (Fighters Megamix's second program reads the disc's directory that way). The buffer has
// its partitions; of the filters, the range of frame addresses and the outputs are applied, not the subheader.
#include "machine.h"
#include "lift.h"
#include "music.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>

namespace satrecomp::machine {

namespace {
    // Interrupt request bits (HIRQ)
    enum : uint16 {
        kCMOK = 0x0001, // command accepted, response ready
        kDRDY = 0x0002, // data ready at the data port
        kCSCT = 0x0004, // a sector was read
        kBFUL = 0x0008, // the buffer is full
        kPEND = 0x0010, // the end of what was to be played
        kDCHG = 0x0020, // the disc was changed
        kESEL = 0x0040, // selector set-up done
        kEHST = 0x0080, // data transfer ended
        kEFLS = 0x0200, // file system command done
        kSCDQ = 0x0400, // subcode read
    };
    constexpr uint32 kBufferSectors = 200;
} // namespace

void Machine::CdReset() {
    m_cd = {};
    for (uint8 i = 0; i < 24; i++) {
        m_cd.filters[i].pass = i;
    }
    m_cd.periodicDue = m_now + m_clock / 75;
}

uint16 Machine::CdRead(uint32 address) {
    auto &cd = m_cd;
    if (address < 0x90000 || address >= 0x98000 || (address & 0xFFFF) < 0x08) { // the data port (0x25818000, 0x25898000)
        if (cd.transferOffset >= cd.transferSize) {
            return 0xFFFF;
        }
        const uint32 offset = cd.transferOffset++;
        if (cd.transferSectors == 0) {
            return cd.transfer[offset];
        }
        // (a sector's data, read from the disc when the transfer comes to it)
        static uint8 sector[2048];
        static uint32 sectorFAD = 0xFFFFFFFF;
        const uint32 fad = cd.transferFAD[offset / 1024];
        if (fad != sectorFAD) {
            sectorFAD = fad;
            if (!satrecomp::ReadDiscSector(fad, sector)) {
                std::fill(std::begin(sector), std::end(sector), 0);
            }
        }
        const uint32 at = (offset % 1024) * 2;
        return static_cast<uint16>((sector[at] << 8) | sector[at + 1]);
    }
    switch (address & 0x3C) {
    case 0x08: return cd.HIRQ;
    case 0x0C: return cd.HIRQMask;
    case 0x18: return cd.CR[0];
    case 0x1C: return cd.CR[1];
    case 0x20: return cd.CR[2];
    case 0x24:
        cd.responseTaken = true; // (from now on the drive reports its status by itself again)
        return cd.CR[3];
    default: return 0;
    }
}

void Machine::CdWrite(uint32 address, uint16 value) {
    auto &cd = m_cd;
    switch (address & 0x3C) {
    case 0x08: cd.HIRQ &= value; break; // (writing 0 to a bit clears it)
    case 0x0C: cd.HIRQMask = value; break;
    case 0x18: cd.command[0] = value; break;
    case 0x1C: cd.command[1] = value; break;
    case 0x20: cd.command[2] = value; break;
    case 0x24:
        cd.command[3] = value;
        CdCommand();
        break;
    default: break;
    }
}

// The usual response: status, what is under the pickup (track 1's control bits, track and index), where
void Machine::CdReport(uint8 status) {
    auto &cd = m_cd;
    if (cd.status == 0x02) { // (stopped: no position)
        cd.CR[0] = static_cast<uint16>((status << 8) | 0xFF);
        cd.CR[1] = cd.CR[2] = cd.CR[3] = 0xFFFF;
        return;
    }
    uint8 track = 1, control = 0x41;
    for (const Disc::Track &t : m_disc.tracks) {
        if (cd.fad >= t.startFAD) {
            track = t.number;
            control = static_cast<uint8>((t.control << 4) | 1);
        }
    }
    cd.CR[0] = static_cast<uint16>((status << 8) | 0x80);
    cd.CR[1] = static_cast<uint16>((control << 8) | track);
    cd.CR[2] = static_cast<uint16>(0x0100 | ((cd.fad >> 16) & 0xFF));
    cd.CR[3] = static_cast<uint16>(cd.fad);
}

// The pickup is where the music is
void Machine::CdMusicPosition() {
    for (const Disc::Track &t : m_disc.tracks) {
        if (t.number == music::CurrentTrack()) {
            m_cd.fad = t.startFAD + music::CurrentSector();
        }
    }
}

void Machine::CdCommand() {
    auto &cd = m_cd;
    const uint8 command = cd.command[0] >> 8;
    cdCommands[command]++;
    ++g_activity;
    uint16 flags = kCMOK;
    switch (command) {
    case 0x00: CdReport(cd.status); break; // status
    case 0x02: { // table of contents: 102 long words at the data port
        std::fill(std::begin(cd.transfer), std::end(cd.transfer), 0xFFFF);
        cd.transferSize = 204;
        cd.transferSectors = 0;
        auto entry = [&](size_t index, uint32 value) {
            cd.transfer[index * 2] = static_cast<uint16>(value >> 16);
            cd.transfer[index * 2 + 1] = static_cast<uint16>(value);
        };
        uint8 first = 1, last = 1, firstControl = 0x41, lastControl = 0x41;
        for (size_t i = 0; i < m_disc.tracks.size(); i++) {
            const Disc::Track &t = m_disc.tracks[i];
            const uint8 control = static_cast<uint8>((t.control << 4) | 1);
            if (t.number >= 1 && t.number <= 99) {
                entry(t.number - 1u, (static_cast<uint32>(control) << 24) | t.startFAD);
            }
            if (i == 0) {
                first = t.number;
                firstControl = control;
            }
            last = t.number;
            lastControl = control;
        }
        entry(99, (static_cast<uint32>(firstControl) << 24) | (static_cast<uint32>(first) << 16));
        entry(100, (static_cast<uint32>(lastControl) << 24) | (static_cast<uint32>(last) << 16));
        entry(101, (static_cast<uint32>(lastControl) << 24) | m_disc.leadOutFAD);
        cd.transferOffset = 0;
        cd.CR[0] = static_cast<uint16>(cd.status << 8);
        cd.CR[1] = 204;
        cd.CR[2] = cd.CR[3] = 0;
        flags |= kDRDY;
        break;
    }
    case 0x03: // session information
        cd.CR[0] = static_cast<uint16>(cd.status << 8);
        cd.CR[1] = 0;
        cd.CR[2] = 0x0100;
        cd.CR[3] = 0;
        break;
    case 0x04: // initialise
        CdReport(cd.status);
        flags |= kESEL;
        break;
    case 0x06: // end of a data transfer: how much was taken
        if (cd.transferSize == 0) {
            cd.CR[0] = static_cast<uint16>((cd.status << 8) | 0xFF);
            cd.CR[1] = 0xFFFF;
        } else {
            cd.CR[0] = static_cast<uint16>((cd.status << 8) | ((cd.transferOffset >> 16) & 0xFF));
            cd.CR[1] = static_cast<uint16>(cd.transferOffset);
        }
        cd.CR[2] = cd.CR[3] = 0;
        cd.transferSize = 0;
        cd.transferOffset = 0;
        cd.transferSectors = 0;
        flags |= kEHST;
        break;
    case 0x10: { // play from a frame address, for a number of sectors
        const uint32 start = ((cd.command[0] & 0xFF) << 16) | cd.command[1];
        const uint32 end = ((cd.command[2] & 0xFF) << 16) | cd.command[3];
        // By track (bit 23 clear: track and index, not a frame address): CD music, which the port plays itself.
        // Steep Slope Sliders starts its music this way, with its own CD code
        const int firstTrack = (start & 0x800000) ? 0 : static_cast<int>((start >> 8) & 0xFF);
        const bool resume = start == 0xFFFFFF && music::GetState() == music::State::Paused;
        if (resume || (firstTrack != 0 && music::IsAudioTrack(firstTrack))) {
            if (resume) {
                music::Resume();
            } else {
                int lastTrack = (end & 0x800000) ? firstTrack : static_cast<int>((end >> 8) & 0xFF);
                if (lastTrack == 0) { // (default: to the end of the disc)
                    lastTrack = m_disc.tracks.empty() ? firstTrack : m_disc.tracks.back().number;
                }
                music::Play(firstTrack, lastTrack, (cd.command[2] >> 8) & 0xF);
            }
            cd.reading = false; // (no sector of it goes into the buffer)
            cd.status = 0x03;
            CdMusicPosition();
            cd.playEnd = 0;
            CdReport(0x04);
            break;
        }
        music::Stop(); // (one pickup: data ends the music)
        // (play mode bit 7: the pickup stays where it is; Burning Rangers makes the range of a voice it is already
        // reading longer that way, counted from the same start)
        const uint32 from = start != 0xFFFFFF ? start & 0x7FFFFF : cd.fad;
        const uint32 to = (end & 0x800000) ? from + (end & 0x7FFFFF) : m_disc.leadOutFAD;
        const bool stay = (cd.command[2] & 0x8000) && cd.fad >= from && cd.fad <= to;
        if (!stay) {
            cd.fad = from;
        }
        cd.playEnd = to;
        cd.status = 0x03;
        cd.reading = true;
        CdReport(0x04); // (it says "seeking" first)
        break;
    }
    case 0x11: { // seek: to a frame address and pause, or stop, or pause where it is
        const uint32 target = ((cd.command[0] & 0xFF) << 16) | cd.command[1];
        cd.reading = false;
        if (target == 0xFFFFFF) {
            music::Pause();
        } else {
            music::Stop();
        }
        if (target == 0xFFFFFF) {
            cd.status = 0x01;
        } else if (target & 0x800000) {
            cd.fad = target & 0x7FFFFF;
            cd.status = 0x01;
        } else if (target == 0) {
            cd.status = 0x02;
        } else {
            cd.status = 0x01;
        }
        CdReport(cd.status);
        break;
    }
    case 0x30: // which filter the drive's sectors go to
        cd.driveFilter = cd.command[2] >> 8;
        CdReport(cd.status);
        flags |= kESEL;
        break;
    case 0x40: // a filter's range of frame addresses
    case 0x44: // ... its mode (which conditions it applies)
    case 0x46: // ... where the sectors go that pass, and those that do not
        if (const uint8 number = cd.command[2] >> 8; number < 24) {
            auto &filter = cd.filters[number];
            const uint8 low = static_cast<uint8>(cd.command[0]);
            if (command == 0x40) {
                filter.start = (static_cast<uint32>(low) << 16) | cd.command[1];
                filter.count = ((cd.command[2] & 0xFFu) << 16) | cd.command[3];
            } else if (command == 0x44) {
                filter.mode = low;
                if (low & 0x80) { // (the conditions back to nothing)
                    filter.mode = 0;
                    filter.start = filter.count = 0;
                }
            } else {
                if (low & 1) {
                    filter.pass = cd.command[1] >> 8;
                }
                if (low & 2) {
                    filter.fail = static_cast<uint8>(cd.command[1]);
                }
            }
        }
        CdReport(cd.status);
        flags |= kESEL;
        break;
    case 0x42: // a filter's subheader conditions (not applied)
    case 0x60: // the sector length
        CdReport(cd.status);
        flags |= kESEL;
        break;
    case 0x48: { // reset the selector: one partition emptied, or what the flags say of all of them
        const uint8 what = static_cast<uint8>(cd.command[0]);
        const uint8 partition = cd.command[2] >> 8;
        uint32 kept = 0;
        for (uint32 i = 0; i < cd.buffered; i++) {
            if (what == 0 ? cd.bufferPartition[i] != partition : !(what & 0x04)) {
                cd.bufferFAD[kept] = cd.bufferFAD[i];
                cd.bufferPartition[kept++] = cd.bufferPartition[i];
            }
        }
        cd.buffered = kept;
        for (uint8 i = 0; i < 24; i++) {
            auto &filter = cd.filters[i];
            if (what & 0x10) {
                filter.mode = 0;
                filter.start = filter.count = 0;
            }
            if (what & 0x40) {
                filter.pass = i;
            }
            if (what & 0x80) {
                filter.fail = 0xFF;
            }
        }
        cd.HIRQ &= ~kBFUL;
        CdResumeIfRoom();
        CdReport(cd.status);
        flags |= kESEL;
        break;
    }
    case 0x50: // buffer size: free sectors, filters, sectors in all
        cd.CR[0] = static_cast<uint16>(cd.status << 8);
        cd.CR[1] = static_cast<uint16>(kBufferSectors - cd.buffered);
        cd.CR[2] = 0x1800;
        cd.CR[3] = kBufferSectors;
        break;
    case 0x51: // sectors in a buffer partition
        cd.CR[0] = static_cast<uint16>(cd.status << 8);
        cd.CR[1] = cd.CR[2] = 0;
        cd.CR[3] = static_cast<uint16>(std::count(cd.bufferPartition, cd.bufferPartition + cd.buffered, static_cast<uint8>(cd.command[2] >> 8)));
        break;
    case 0x52: { // calculate the actual size of sectors: offset, partition, count
        uint8 indices[200];
        cd.actualSize = CdSectorRange(indices) * 1024;
        CdReport(cd.status);
        flags |= kESEL;
        break;
    }
    case 0x53: // the actual size (words)
        cd.CR[0] = static_cast<uint16>((cd.status << 8) | ((cd.actualSize >> 16) & 0xFF));
        cd.CR[1] = static_cast<uint16>(cd.actualSize);
        cd.CR[2] = cd.CR[3] = 0;
        break;
    case 0x54: { // a sector's information: its frame address, file and channel, submode and coding
        uint8 indices[200];
        const uint32 fad = CdSectorRange(indices) ? cd.bufferFAD[indices[0]] : 0;
        cd.CR[0] = static_cast<uint16>((cd.status << 8) | ((fad >> 16) & 0xFF));
        cd.CR[1] = static_cast<uint16>(fad);
        cd.CR[2] = cd.CR[3] = 0;
        flags |= kESEL;
        break;
    }
    case 0x61: // sectors' data to the data port
    case 0x62: // sectors deleted from the buffer
    case 0x63: { // both
        uint8 indices[200];
        const uint32 count = CdSectorRange(indices);
        if (command != 0x62) {
            for (uint32 i = 0; i < count; i++) {
                cd.transferFAD[i] = cd.bufferFAD[indices[i]];
            }
            cd.transferSectors = count;
            cd.transferSize = count * 1024;
            cd.transferOffset = 0;
            flags |= kDRDY;
        }
        if (command != 0x61) {
            uint32 kept = 0, next = 0;
            for (uint32 i = 0; i < cd.buffered; i++) {
                if (next < count && indices[next] == i) {
                    next++;
                    continue;
                }
                cd.bufferFAD[kept] = cd.bufferFAD[i];
                cd.bufferPartition[kept++] = cd.bufferPartition[i];
            }
            cd.buffered = kept;
            cd.HIRQ &= ~kBFUL;
            CdResumeIfRoom();
            if (command == 0x62) {
                flags |= kEHST;
            }
        }
        CdReport(cd.status);
        break;
    }
    case 0x75: // abort file
        CdReport(cd.status);
        flags |= kEFLS;
        break;
    case 0xE0: // authenticate the disc
        cd.CR[0] = static_cast<uint16>((cd.status << 8) | 0xFF);
        cd.CR[1] = cd.CR[2] = cd.CR[3] = 0xFFFF;
        flags |= kEFLS;
        break;
    default: {
        static bool reported[256];
        if (!reported[command]) {
            reported[command] = true;
            fprintf(stderr, "CD drive: command %02X is not one this machine knows (%04X %04X %04X %04X)\n", command, cd.command[0],
                    cd.command[1], cd.command[2], cd.command[3]);
        }
        CdReport(cd.status);
        break;
    }
    }
    cd.HIRQ |= flags;
    cd.responseTaken = false;
    // Debugging aid (SATRECOMP_CD_TRACE=1): every command and the response
    static const bool trace = getenv("SATRECOMP_CD_TRACE") != nullptr;
    if (trace) {
        fprintf(stderr, "cd cmd %04X %04X %04X %04X -> %04X %04X %04X %04X (HIRQ %04X)\n", cd.command[0], cd.command[1], cd.command[2],
                cd.command[3], cd.CR[0], cd.CR[1], cd.CR[2], cd.CR[3], cd.HIRQ);
    }
}

// 150 times a second while the drive reads (data is read at double speed): a sector goes into the buffer,
// until that is full or the end of what was asked for is reached
void Machine::CdPeriodic() {
    auto &cd = m_cd;
    cd.periodicDue += m_clock / 150;
    cd.HIRQ |= kSCDQ; // (with every periodic report, the drive stopped too: Fighters Megamix's file library waits for it)
    if (music::GetState() == music::State::Playing) {
        CdMusicPosition();
    } else if (cd.status == 0x03 && music::GetState() == music::State::Paused) { // (played to its end)
        cd.status = 0x01;
        cd.HIRQ |= kPEND;
        ++g_activity;
    }
    if (cd.responseTaken) {
        CdReport(cd.status | 0x20); // the periodic report (marked as one)
    }
    if (!cd.reading) {
        return;
    }
    if (cd.fad >= cd.playEnd) {
        cd.reading = false;
        cd.status = 0x01;
        cd.HIRQ |= kPEND;
        ++g_activity;
        return;
    }
    if (const uint8 partition = CdFilterSector(cd.fad); partition < 24) {
        cd.bufferFAD[cd.buffered] = cd.fad;
        cd.bufferPartition[cd.buffered++] = partition;
    }
    cd.fad++;
    cd.HIRQ |= kCSCT;
    if (cd.fad >= cd.playEnd) {
        // (the last sector asked for: the drive pauses there at once, as Ymir's does; Fighters Megamix's movie
        // player looks at the status straight after taking that sector)
        cd.reading = false;
        cd.status = 0x01;
        cd.HIRQ |= kPEND;
    } else if (cd.buffered >= kBufferSectors) {
        cd.reading = false; // (it waits there, still "playing", until the buffer is emptied)
        cd.HIRQ |= kBFUL;
    }
    ++g_activity;
}

// The sectors a command names: CR3 the partition, CR2 the first (0xFFFF: the last one), CR4 how many (0xFFFF:
// to the end). Gives how many there are, and where in the buffer each one is
uint32 Machine::CdSectorRange(uint8 (&indices)[200]) const {
    const auto &cd = m_cd;
    const uint8 partition = cd.command[2] >> 8;
    uint32 held = 0;
    for (uint32 i = 0; i < cd.buffered; i++) {
        if (cd.bufferPartition[i] == partition) {
            indices[held++] = static_cast<uint8>(i);
        }
    }
    const uint32 offset = cd.command[1], wanted = cd.command[3];
    const uint32 first = offset == 0xFFFF ? (held ? held - 1 : 0) : std::min<uint32>(offset, held);
    const uint32 count = wanted == 0xFFFF ? held - first : std::min<uint32>(wanted, held - first);
    std::copy(indices + first, indices + first + count, indices);
    return count;
}

// The partition a sector from the drive goes to (0xFF: it is thrown away). Burning Rangers keeps its music and
// its voices in two partitions and reads from both by turns
uint8 Machine::CdFilterSector(uint32 fad) const {
    uint8 number = m_cd.driveFilter;
    for (int step = 0; step < 24 && number < 24; step++) {
        const auto &filter = m_cd.filters[number];
        if (!(filter.mode & 0x40) || (fad >= filter.start && fad - filter.start < filter.count)) {
            return filter.pass;
        }
        number = filter.fail;
    }
    return 0xFF;
}

// A play that stopped with the buffer full (still "playing") goes on when sectors are taken out of it, as the
// drive does: Fighters Megamix's movie player reads ahead until the buffer is full, then takes sectors as it
// shows the movie
void Machine::CdResumeIfRoom() {
    auto &cd = m_cd;
    if (cd.status == 0x03 && !cd.reading && cd.fad < cd.playEnd && cd.buffered < kBufferSectors) {
        cd.reading = true;
    }
}

} // namespace satrecomp::machine

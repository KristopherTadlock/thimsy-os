// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

// What nano/NanoTsPacket.h says of the packets that ts_packet.rs sends, a line for each.
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "NanoTsPacket.h"

int main() {
    printf("%d %" PRId64 " %" PRId64 "\n", nanots::kPacket, nanots::kSecond, nanots::kPtsWrap);
    uint8_t question[nanots::kPacket + 4 + 8 + 8];
    while (fread(question, sizeof(question), 1, stdin) == 1) {
        int32_t pid;
        int64_t a, b, pts = -1;
        memcpy(&pid, question + nanots::kPacket, sizeof(pid));
        memcpy(&a, question + nanots::kPacket + 4, sizeof(a));
        memcpy(&b, question + nanots::kPacket + 12, sizeof(b));
        printf("%" PRId64 " ", nanots::packetPcr(question, pid));
        nanots::TsPacket p;
        if (nanots::readPacket(question, p)) {
            if (!nanots::pesPts(p.payload, (size_t)p.len, pts)) pts = -1;
            if (p.payload + p.len != question + nanots::kPacket) return 1;
            printf("%d %d %d %d %" PRId64, p.pid, p.start, p.cc, p.len, pts);
        } else {
            printf("none");
        }
        printf(" %" PRId64 "\n", nanots::ptsDiff(a, b));
    }
    return 0;
}

// update: what ./update.sh on the Mac needs here, to give this computer another kernel and system. Only for user 0.
//   update state                whether this start is a trial, and how long it still has to be kept
//   update read COUNT           the first sectors of what the firmware starts from
//   update write                changes some of them: "X51U", how many, their sum, then each one's number and 512 bytes.
//                               Nothing is written unless all of it has come, and then all is read again
//   update try                  starts again on trial: with the kernel tryboot.txt names, /System.next and /Apps.next
//   update keep                 this trial is what X51 starts from now on
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"

#define RECORD 516u
#define MOST_RECORDS 65536u

static int complain(const char *what, int status) { fprintf(stderr, "update: %s: %s\n", what, strerror(-status)); return 1; }

static size_t readAll(void *memory, size_t count) {
    size_t have = 0;
    while (have < count) {
        ssize_t got = read(0, (uint8_t *)memory + have, count - have);
        if (got <= 0) break;
        have += (size_t)got;
    }
    return have;
}

static int writeSectors(void) {
    struct { char mark[4]; uint32_t count, sum; } head;
    if (readAll(&head, sizeof head) != sizeof head || memcmp(head.mark, "X51U", 4) != 0 || head.count > MOST_RECORDS) { fprintf(stderr, "update: that is no list of sectors\n"); return 1; }
    size_t byteCount = (size_t)head.count * RECORD;
    uint8_t *records = malloc(byteCount ? byteCount : 1), again[512];
    if (!records) return complain("memory", -ENOMEM);
    uint32_t sum = 0, number;
    size_t have = readAll(records, byteCount);
    for (size_t at = 0; at < have; at++) sum = sum * 31 + records[at];
    if (have != byteCount || sum != head.sum) { fprintf(stderr, "update: not all of it has come: nothing is changed\n"); return 1; }
    for (int isCheck = 0; isCheck < 2; isCheck++) for (uint32_t index = 0; index < head.count; index++) {
        uint8_t *record = records + (size_t)index * RECORD;
        memcpy(&number, record, 4);
        int status = x51ControlUpdate(isCheck ? X51UpdateRead : X51UpdateWrite, number, 1, isCheck ? again : record + 4);
        if (status < 0) return complain(isCheck ? "reading again" : "writing", status);
        if (isCheck && memcmp(again, record + 4, 512) != 0) { fprintf(stderr, "update: sector %u is not what was written\n", (unsigned)number); return 1; }
    }
    printf("%u sectors written and read again\n", (unsigned)head.count);
    return 0;
}

static int readSectors(uint32_t count) {
    static uint8_t memory[X51_UPDATE_SECTORS * 512];
    for (uint32_t first = 0; first < count;) {
        uint32_t part = count - first < X51_UPDATE_SECTORS ? count - first : X51_UPDATE_SECTORS;
        int status = x51ControlUpdate(X51UpdateRead, first, part, memory);
        if (status < 0) return complain("reading", status);
        for (size_t done = 0; done < part * 512u;) {
            ssize_t put = write(1, memory + done, part * 512u - done);
            if (put <= 0) return 1;
            done += (size_t)put;
        }
        first += part;
    }
    return 0;
}

int main(int count, char **arguments) {
    const char *what = count > 1 ? arguments[1] : "";
    struct X51UpdateState state;
    int status = x51ControlUpdate(X51UpdateGetState, 0, 0, &state);
    if (status < 0) return complain("this kernel", status);
    if (strcmp(what, "state") == 0) {
        if (state.isTrial) printf("trial, %u seconds left\n", (unsigned)state.secondsLeft); else printf("usual, %u sectors to start from\n", (unsigned)state.sectorCount);
        return 0;
    }
    if (strcmp(what, "read") == 0 && count == 3) return readSectors((uint32_t)strtoul(arguments[2], NULL, 10));
    if (strcmp(what, "write") == 0) return writeSectors();
    if (strcmp(what, "keep") == 0) {
        if (!state.isTrial) { fprintf(stderr, "update: this start is no trial\n"); return 1; }
        status = x51ControlUpdate(X51UpdateKeep, 0, 0, NULL);
        return status < 0 ? complain("keeping it", status) : 0;
    }
    if (strcmp(what, "try") == 0) {
        status = x51ControlUpdate(X51UpdateTry, 0, 0, NULL);
        if (status < 0) return complain("the firmware", status);
        if (fork() == 0) { // whoever asked from far away hears first that it was done
            setpgid(0, 0);
            for (int file = 0; file < 3; file++) close(file);
            sleep(2);
            x51SwitchPower(X51PowerRestart);
            _exit(1);
        }
        return 0;
    }
    fprintf(stderr, "usage: update state | read COUNT | write | try | keep\n");
    return 2;
}

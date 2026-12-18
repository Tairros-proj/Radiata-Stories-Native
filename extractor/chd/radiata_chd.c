// Streaming CD/DVD CHD input for the verified asset installer.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#include <libchdr/chd.h>

enum { SECTORS = 2246480, PAYLOAD = 2048, CD_UNIT = 2448 };

static int valid_header(const chd_header *h) {
    return h && h->version == 5 && (h->unitbytes == CD_UNIT || h->unitbytes == PAYLOAD)
        && h->logicalbytes == (uint64_t)SECTORS * h->unitbytes && h->unitcount == SECTORS
        && h->hunkbytes != 0 && h->hunkbytes <= 1024 * 1024 && h->hunkbytes % h->unitbytes == 0
        && h->hunkcount == (h->logicalbytes + h->hunkbytes - 1) / h->hunkbytes;
}

static int absent(chd_file *chd, uint32_t tag, uint32_t index) {
    char scratch;
    return chd_get_metadata(chd, tag, index, &scratch, 1, NULL, NULL, NULL)
        == CHDERR_METADATA_NOT_FOUND;
}

static int payload_offset(chd_file *chd, uint32_t unit) {
    char buf[512] = {0}, mode[32], sub[32], pregap[32], pgsub[32], extra;
    uint32_t len = 0;
    if (!absent(chd, GDROM_TRACK_METADATA_TAG, 0) || !absent(chd, GDROM_OLD_METADATA_TAG, 0)
        || !absent(chd, CDROM_OLD_METADATA_TAG, 0) || !absent(chd, HARD_DISK_METADATA_TAG, 0))
        return -1;
    if (unit == PAYLOAD)
        return absent(chd, CDROM_TRACK_METADATA_TAG, 0) && absent(chd, CDROM_TRACK_METADATA2_TAG, 0)
            && chd_get_metadata(chd, DVD_METADATA_TAG, 0, buf, sizeof(buf), NULL, NULL, NULL) == CHDERR_NONE ? 0 : -1;
    if (!absent(chd, DVD_METADATA_TAG, 0))
        return -1;
    const int extended = !absent(chd, CDROM_TRACK_METADATA2_TAG, 0);
    const uint32_t tag = extended ? CDROM_TRACK_METADATA2_TAG : CDROM_TRACK_METADATA_TAG;
    if ((extended && !absent(chd, CDROM_TRACK_METADATA_TAG, 0)) || !absent(chd, tag, 1)
        || chd_get_metadata(chd, tag, 0, buf, sizeof(buf)-1, &len, NULL, NULL) != CHDERR_NONE
        || len >= sizeof(buf) || strlen(buf) + 1 < len)
        return -1;
    int frames = 0, first = 0, last = 0;
    if (extended) {
        if (sscanf(buf, "TRACK:1 TYPE:%31s SUBTYPE:%31s FRAMES:%8d PREGAP:%8d PGTYPE:%31s PGSUB:%31s POSTGAP:%8d %c",
                   mode, sub, &frames, &first, pregap, pgsub, &last, &extra) != 7 || first || last)
            return -1;
    } else if (sscanf(buf, "TRACK:1 TYPE:%31s SUBTYPE:%31s FRAMES:%8d %c",
                       mode, sub, &frames, &extra) != 3)
        return -1;
    if (frames != SECTORS)
        return -1;
    if (!strcmp(mode, "MODE1") || !strcmp(mode, "MODE1/2048")) return 0;
    if (!strcmp(mode, "MODE1_RAW") || !strcmp(mode, "MODE1/2352")) return 16;
    return -1;
}

static int stream(chd_file *chd, const chd_header *h, FILE *out, size_t offset) {
    unsigned char *buf = malloc(h->hunkbytes);
    if (!buf) return 1;
    uint32_t done = 0, progress = 10;
    int status = 1;
    for (uint32_t block = 0; block < h->hunkcount; block++) {
        chd_error err = chd_read(chd, block, buf);
        if (err != CHDERR_NONE) {
            fprintf(stderr, "CHD read failed at hunk %u: %s\n", block, chd_error_string(err));
            goto finish;
        }
        uint32_t count = h->hunkbytes / h->unitbytes;
        if (count > SECTORS - done) count = SECTORS - done;
        if (h->unitbytes == CD_UNIT) {
            for (uint32_t i = 0; i < count; ++i) {
                unsigned char *sector = buf + i * CD_UNIT;
                if (offset == 16 && sector[15] != 1) {
                    fprintf(stderr, "Not a Mode 1 raw sector at %u.\n", done + i);
                    goto finish;
                }
                memmove(buf + i * PAYLOAD, sector + offset, PAYLOAD);
            }
        }
        if (fwrite(buf, PAYLOAD, count, out) != count) {
            fprintf(stderr, "Cannot write temporary disc image. Check free space.\n");
            goto finish;
        }
        done += count;
        if (done * 100 >= SECTORS * progress) {
            fprintf(stderr, "  CHD: %u%%\n", progress);
            progress += 10;
        }
    }
    status = done != SECTORS;
finish:
    free(buf);
    return status;
}

int wmain(int argc, wchar_t **argv) {
    if (argc != 3) {
        fprintf(stderr, "Usage: radiata_chd.exe INPUT.chd NEW_OUTPUT.iso\n");
        return 2;
    }
    FILE *in = _wfsopen(argv[1], L"rb", _SH_DENYWR);
    if (!in) {
        fprintf(stderr, "Cannot open input CHD.\n");
        return 1;
    }
    chd_header header;
    chd_file *chd = NULL;
    int status = 1;
    if (chd_read_header_file(in, &header) != CHDERR_NONE || !valid_header(&header)) {
        fprintf(stderr, "Expected a CHD v5 image of the US SLUS-21262 disc (2246480 sectors).\n");
        goto finish;
    }
    rewind(in);
    chd_error err = chd_open_file(in, CHD_OPEN_READ, NULL, &chd);
    if (err != CHDERR_NONE) {
        fprintf(stderr, "Cannot open standalone CHD: %s\n", chd_error_string(err));
        goto finish;
    }
    int offset = payload_offset(chd, header.unitbytes);
    if (offset < 0) {
        fprintf(stderr, "Expected DVD or single-track Mode 1 CHD without gaps.\n");
        goto finish;
    }
    int fd = -1;
    if (_wsopen_s(&fd, argv[2], _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                  _SH_DENYRW, _S_IREAD | _S_IWRITE)) {
        fprintf(stderr, "Cannot create fresh temporary ISO. Existing files are not overwritten.\n");
        goto finish;
    }
    FILE *out = _fdopen(fd, "wb");
    if (out) {
        status = stream(chd, &header, out, (size_t)offset);
        if (fclose(out)) status = 1;
    } else {
        _close(fd);
    }
    if (status) _wremove(argv[2]);
finish:
    if (chd) chd_close(chd);
    fclose(in);
    return status;
}

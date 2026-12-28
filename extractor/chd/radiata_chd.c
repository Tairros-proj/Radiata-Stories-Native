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
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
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

// A decoder owns its own map, codec state, file cursor and bounded buffer.
// Contiguous runs retain libchdr's sequential map fast path. Keep the
// second reader within one adjacent run rather than splitting the image.
enum { RUN_BYTES = 1024 * 1024 };
typedef struct {
    chd_file *chd;
    const chd_header *header;
    size_t offset;
    unsigned char *data;
    uint32_t first, blocks, sectors;
    HANDLE start, complete;
    int error;
} decoder;

static int decode_run(decoder *job) {
    const chd_header *h = job->header;
    const uint32_t per = h->hunkbytes / h->unitbytes;
    job->sectors = 0;
    for (uint32_t index = 0; index < job->blocks; ++index) {
        const uint32_t block = job->first + index;
        const uint32_t done = block * per;
        unsigned char *buf = job->data + job->sectors * PAYLOAD;
        chd_error err = chd_read(job->chd, block, buf);
        if (err != CHDERR_NONE) {
            fprintf(stderr, "CHD read failed at hunk %u: %s\n", block, chd_error_string(err));
            return 1;
        }
        uint32_t count = per;
        if (count > SECTORS - done) count = SECTORS - done;
        if (h->unitbytes == CD_UNIT) {
            for (uint32_t i = 0; i < count; ++i) {
                unsigned char *sector = buf + i * CD_UNIT;
                if (job->offset == 16 && sector[15] != 1) {
                    fprintf(stderr, "Not a Mode 1 raw sector at %u.\n", done + i);
                    return 1;
                }
                memmove(buf + i * PAYLOAD, sector + job->offset, PAYLOAD);
            }
        }
        job->sectors += count;
    }
    return 0;
}

static unsigned __stdcall run_worker(void *arg) {
    decoder *job = arg;
    while (WaitForSingleObject(job->start, INFINITE) == WAIT_OBJECT_0 && job->blocks) {
        job->error = decode_run(job);
        if (!SetEvent(job->complete)) break;
    }
    return 0;
}

static int stream(chd_file *chd, const chd_header *h, FILE *out, size_t offset, const wchar_t *path, int single) {
    decoder primary = {0}, other = {0};
    HANDLE thread = NULL;
    FILE *second = NULL;
    DWORD_PTR allowed, system_mask;
    const uint32_t run = RUN_BYTES / h->hunkbytes;
    uint32_t done = 0, progress = 10;
    int status = 1;
    primary.chd = chd;
    primary.header = other.header = h;
    primary.offset = other.offset = offset;
    primary.data = malloc(RUN_BYTES);
    if (!primary.data) return 1;
    if (!single && GetProcessAffinityMask(GetCurrentProcess(), &allowed, &system_mask) && (allowed & (allowed-1))) {
        second = _wfsopen(path, L"rb", _SH_DENYWR);
        if (second && chd_open_file(second, CHD_OPEN_READ, NULL, &other.chd) == CHDERR_NONE) {
            const chd_header *h2 = chd_get_header(other.chd);
            if (!valid_header(h2) || h2->hunkbytes != h->hunkbytes || h2->unitbytes != h->unitbytes ||
                memcmp(h->sha1, h2->sha1, CHD_SHA1_BYTES) || payload_offset(other.chd, h2->unitbytes) != (int)offset) {
                fprintf(stderr, "CHD metadata changed during open.\n");
                goto finish;
            }
            other.data = malloc(RUN_BYTES);
            other.start = CreateEventW(NULL, FALSE, FALSE, NULL);
            other.complete = CreateEventW(NULL, FALSE, FALSE, NULL);
            if (other.data && other.start && other.complete)
                thread = (HANDLE)_beginthreadex(NULL, 0, run_worker, &other, 0, NULL);
        }
    }
    fprintf(stderr, "  CHD: %u decoder(s)\n", thread ? 2u : 1u);
    for (uint32_t next = 0; next < h->hunkcount;) {
        primary.first = next;
        primary.blocks = min(run, h->hunkcount - next);
        next += primary.blocks;
        other.first = next;
        other.blocks = thread ? min(run, h->hunkcount - next) : 0;
        next += other.blocks;
        if (other.blocks && !SetEvent(other.start)) goto finish;
        int failed = decode_run(&primary);
        if (other.blocks) {
            HANDLE signals[] = {other.complete, thread};
            if (WaitForMultipleObjects(2, signals, FALSE, INFINITE) != WAIT_OBJECT_0 || other.error)
                goto finish;
        }
        if (failed) goto finish;
        if (fwrite(primary.data, PAYLOAD, primary.sectors, out) != primary.sectors ||
            (other.blocks && fwrite(other.data, PAYLOAD, other.sectors, out) != other.sectors)) {
            fprintf(stderr, "Cannot write temporary disc image. Check free space.\n");
            goto finish;
        }
        done += primary.sectors + (other.blocks ? other.sectors : 0);
        if (done * 100 >= SECTORS * progress) {
            fprintf(stderr, "  CHD: %u%%\n", progress);
            progress += 10;
        }
    }
    status = done != SECTORS;
finish:
    if (thread) {
        other.blocks = 0;
        SetEvent(other.start);
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
    if (other.complete) CloseHandle(other.complete);
    if (other.start) CloseHandle(other.start);
    if (other.chd) chd_close(other.chd);
    if (second) fclose(second);
    free(other.data);
    free(primary.data);
    return status;
}

// The direct reader shares the exact same metadata, raw-sector and libchdr
// hunk checks as the sequential decoder. All addresses are normalized DVD
// bytes, not physical CD offsets. Windows x64 is little endian.
static int serve(chd_file *chd, const chd_header *h, size_t offset) {
    const uint64_t total = (uint64_t)SECTORS * PAYLOAD;
    const uint32_t stride = h->hunkbytes / h->unitbytes * PAYLOAD;
    const uint32_t max_blocks = RUN_BYTES / h->hunkbytes;
    const uint8_t ready[8] = {'R','C','H','D',1,0,0,0};
    decoder job = {0};
    int status = 1;
    job.chd = chd;
    job.header = h;
    job.offset = offset;
    if (_setmode(_fileno(stdin), _O_BINARY) == -1 || _setmode(_fileno(stdout), _O_BINARY) == -1)
        return 1;
    job.data = malloc(RUN_BYTES);
    if (!job.data) return 1;
    if (fwrite(ready, 1, sizeof(ready), stdout) != sizeof(ready) || fflush(stdout))
        goto finish;
    for (;;) {
        uint64_t request[2];
        size_t got = fread(request, 1, sizeof(request), stdin);
        if (!got && feof(stdin)) {
            status = 0;
            break;
        }
        if (got != sizeof(request) || request[0] >= total ||
            !request[1] || request[1] > 4 * RUN_BYTES || request[1] > total - request[0]) {
            fprintf(stderr, "Invalid CHD read request.\n");
            break;
        }
        uint64_t at = request[0];
        uint32_t left = (uint32_t)request[1];
        while (left) {
            const uint32_t skip = (uint32_t)(at % stride);
            job.first = (uint32_t)(at / stride);
            job.blocks = min(max_blocks, (skip + left + stride - 1) / stride);
            if (decode_run(&job)) goto finish;
            const uint32_t take = min(left, job.sectors * PAYLOAD - skip);
            if (!take || fwrite(job.data + skip, 1, take, stdout) != take) goto finish;
            at += take;
            left -= take;
        }
        if (fflush(stdout)) break;
    }
finish:
    free(job.data);
    return status;
}

int wmain(int argc, wchar_t **argv) {
    const int single = argc == 4 && wcscmp(argv[1], L"--single") == 0;
    if (!single && (argc != 3 || wcscmp(argv[1], L"--single") == 0)) {
        fprintf(stderr, "Usage: radiata_chd.exe [--single] INPUT.chd NEW_OUTPUT.iso or --read INPUT.chd\n");
        return 2;
    }
    const int direct = !single && wcscmp(argv[1], L"--read") == 0;
    const wchar_t *input = argv[direct || single ? 2 : 1];
    const wchar_t *output = argv[single ? 3 : 2];
    FILE *in = _wfsopen(input, L"rb", _SH_DENYWR);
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
    if (direct) {
        status = serve(chd, &header, (size_t)offset);
        goto finish;
    }
    int fd = -1;
    if (_wsopen_s(&fd, output, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                  _SH_DENYRW, _S_IREAD | _S_IWRITE)) {
        fprintf(stderr, "Cannot create fresh temporary ISO. Existing files are not overwritten.\n");
        goto finish;
    }
    FILE *out = _fdopen(fd, "wb");
    if (out) {
        status = stream(chd, &header, out, (size_t)offset, input, single);
        if (fclose(out)) status = 1;
    } else {
        _close(fd);
    }
    if (status) _wremove(output);
finish:
    if (chd) chd_close(chd);
    fclose(in);
    return status;
}

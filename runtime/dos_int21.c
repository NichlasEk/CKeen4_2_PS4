#define _POSIX_C_SOURCE 200809L
#include "dos_runtime.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define MAX_DOS_HANDLES 64
#define MAX_MEM_BLOCKS  256

typedef struct {
    bool used;
    int fd;
    char path[512];
} DosHandle;

typedef struct {
    bool used;
    uint16_t seg;
    uint16_t paras;
} MemBlock;

#ifdef __ORBIS__
extern void ps4_trace(const char *msg);
#endif

static char g_data_dir[512] = ".";
static DosHandle g_handles[MAX_DOS_HANDLES];
static MemBlock g_blocks[MAX_MEM_BLOCKS];
static uint16_t g_arena_start = 0x4000;
static uint16_t g_arena_end = DOS_TOP_SEG;
static uint16_t g_dta_seg = DOS_PSP_SEG;
static uint16_t g_dta_off = 0x0080;

/* FindFirst / FindNext state */
static char g_find_pattern[256];
static DIR *g_find_dir = NULL;

static void read_dos_asciiz(DosCpu *cpu, uint16_t seg, uint16_t off, char *out, size_t max_len) {
    size_t i = 0;
    while (i + 1 < max_len) {
        uint8_t c = dos_r8(cpu, seg, (uint16_t)(off + i));
        if (c == 0) break;
        out[i++] = (char)c;
    }
    out[i] = '\0';
}

/* Case-insensitive filename resolution inside g_data_dir */
static bool resolve_dos_path(const char *dos_name, char *out_path, size_t out_sz, bool for_create) {
    /* Strip drive prefix (e.g. "C:") and leading slashes/backslashes */
    const char *p = dos_name;
    if (p[0] && p[1] == ':') p += 2;
    while (*p == '\\' || *p == '/') p++;

    /* Extract basename (Keen 4 accesses files in its working directory) */
    char clean[256];
    size_t ci = 0;
    for (; *p && ci + 1 < sizeof(clean); p++) {
        clean[ci++] = (*p == '\\') ? '/' : *p;
    }
    clean[ci] = '\0';

    /* Try exact path first */
    snprintf(out_path, out_sz, "%s/%s", g_data_dir, clean);
    if (access(out_path, F_OK) == 0) {
        return true;
    }

    /* Case-insensitive lookup in g_data_dir */
    DIR *d = opendir(g_data_dir);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (strcasecmp(ent->d_name, clean) == 0) {
                snprintf(out_path, out_sz, "%s/%s", g_data_dir, ent->d_name);
                closedir(d);
                return true;
            }
        }
        closedir(d);
    }

    if (for_create) {
        /* Uppercase DOS filename convention for new save/config files */
        for (size_t i = 0; clean[i]; i++) {
            clean[i] = (char)toupper((unsigned char)clean[i]);
        }
        snprintf(out_path, out_sz, "%s/%s", g_data_dir, clean);
        return true;
    }
    return false;
}

static bool wildcard_match(const char *pat, const char *str) {
    while (*pat && *str) {
        if (*pat == '*') {
            pat++;
            if (!*pat) return true;
            while (*str) {
                if (wildcard_match(pat, str)) return true;
                str++;
            }
            return false;
        }
        if (*pat == '?' || toupper((unsigned char)*pat) == toupper((unsigned char)*str)) {
            pat++;
            str++;
        } else {
            return false;
        }
    }
    while (*pat == '*') pat++;
    return (*pat == '\0' && *str == '\0');
}

/* Simple paragraph memory allocator (handles Borland c0l + ID_MM) */
static void mem_init(uint16_t psp_seg, uint16_t heap_start_seg) {
    memset(g_blocks, 0, sizeof(g_blocks));
    g_arena_start = heap_start_seg;
    g_arena_end = DOS_TOP_SEG;

    /* Block 0: the main program block starting at PSP */
    g_blocks[0].used = true;
    g_blocks[0].seg = psp_seg;
    g_blocks[0].paras = (uint16_t)(heap_start_seg - psp_seg);
}

static uint16_t mem_find_largest_free(uint16_t *out_seg) {
    /* Sort used blocks by segment */
    uint16_t starts[MAX_MEM_BLOCKS], ends[MAX_MEM_BLOCKS];
    int n = 0;
    for (int i = 0; i < MAX_MEM_BLOCKS; i++) {
        if (g_blocks[i].used) {
            starts[n] = g_blocks[i].seg;
            ends[n] = (uint16_t)(g_blocks[i].seg + g_blocks[i].paras);
            n++;
        }
    }
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            if (starts[j] < starts[i]) {
                uint16_t ts = starts[i], te = ends[i];
                starts[i] = starts[j]; ends[i] = ends[j];
                starts[j] = ts; ends[j] = te;
            }
        }
    }

    uint16_t best_seg = 0, best_size = 0;
    uint16_t cur = DOS_PSP_SEG;
    for (int i = 0; i < n; i++) {
        if (starts[i] > cur) {
            uint16_t gap = (uint16_t)(starts[i] - cur);
            if (gap > best_size) {
                best_size = gap;
                best_seg = cur;
            }
        }
        if (ends[i] > cur) cur = ends[i];
    }
    if (g_arena_end > cur) {
        uint16_t gap = (uint16_t)(g_arena_end - cur);
        if (gap > best_size) {
            best_size = gap;
            best_seg = cur;
        }
    }
    if (out_seg) *out_seg = best_seg;
    return best_size;
}

static uint16_t mem_alloc(uint16_t paras, uint16_t *largest_avail) {
    uint16_t best_seg = 0;
    uint16_t largest = mem_find_largest_free(&best_seg);
    if (largest_avail) *largest_avail = largest;
    if (paras == 0 || paras > largest) return 0;

    for (int i = 0; i < MAX_MEM_BLOCKS; i++) {
        if (!g_blocks[i].used) {
            g_blocks[i].used = true;
            g_blocks[i].seg = best_seg;
            g_blocks[i].paras = paras;
            return best_seg;
        }
    }
    return 0;
}

static bool mem_free(uint16_t seg) {
    for (int i = 0; i < MAX_MEM_BLOCKS; i++) {
        if (g_blocks[i].used && g_blocks[i].seg == seg) {
            g_blocks[i].used = false;
            return true;
        }
    }
    return false;
}

static bool mem_resize(uint16_t seg, uint16_t new_paras, uint16_t *max_avail) {
    int idx = -1;
    for (int i = 0; i < MAX_MEM_BLOCKS; i++) {
        if (g_blocks[i].used && g_blocks[i].seg == seg) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        if (max_avail) *max_avail = 0;
        return false;
    }

    uint16_t limit = g_arena_end;
    for (int i = 0; i < MAX_MEM_BLOCKS; i++) {
        if (g_blocks[i].used && i != idx && g_blocks[i].seg > seg && g_blocks[i].seg < limit) {
            limit = g_blocks[i].seg;
        }
    }
    uint16_t avail = (uint16_t)(limit - seg);
    if (max_avail) *max_avail = avail;
    if (new_paras > avail) return false;
    g_blocks[idx].paras = new_paras;
    return true;
}

void dos_int21_init(DosCpu *cpu, const char *data_dir, uint16_t heap_start_seg) {
    (void)cpu;
    snprintf(g_data_dir, sizeof(g_data_dir), "%s", data_dir ? data_dir : ".");
    memset(g_handles, 0, sizeof(g_handles));
    /* Reserve standard DOS handles 0..4 (stdin, stdout, stderr, stdaux, stdprn) */
    for (int i = 0; i < 5; i++) {
        g_handles[i].used = true;
        g_handles[i].fd = (i <= 2) ? i : -1;
    }
    mem_init(DOS_PSP_SEG, heap_start_seg);
    g_dta_seg = DOS_PSP_SEG;
    g_dta_off = 0x0080;
}

void dos_int21_shutdown(void) {
    if (g_find_dir) {
        closedir(g_find_dir);
        g_find_dir = NULL;
    }
    for (int i = 5; i < MAX_DOS_HANDLES; i++) {
        if (g_handles[i].used && g_handles[i].fd >= 0) {
            close(g_handles[i].fd);
            g_handles[i].used = false;
            g_handles[i].fd = -1;
        }
    }
}

static bool fill_next_find(DosCpu *cpu) {
    if (!g_find_dir) return false;
    struct dirent *ent;
    while ((ent = readdir(g_find_dir)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (!wildcard_match(g_find_pattern, ent->d_name)) continue;

        /* Get file size safely via open + lseek (PS4 ABI safe: no stat().st_size!) */
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", g_data_dir, ent->d_name);
        uint32_t fsize = 0;
        int fd = open(full, O_RDONLY);
        if (fd >= 0) {
            off_t end = lseek(fd, 0, SEEK_END);
            if (end > 0) fsize = (uint32_t)end;
            close(fd);
        }

        /* Populate 43-byte DOS DTA FindData */
        for (uint16_t i = 0; i < 43; i++) dos_w8(cpu, g_dta_seg, (uint16_t)(g_dta_off + i), 0);
        dos_w8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 21), 0x20); /* archive attr */
        dos_w16(cpu, g_dta_seg, (uint16_t)(g_dta_off + 26), (uint16_t)(fsize & 0xFFFFu));
        dos_w16(cpu, g_dta_seg, (uint16_t)(g_dta_off + 28), (uint16_t)(fsize >> 16));
        for (int i = 0; i < 12 && ent->d_name[i]; i++) {
            dos_w8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 30 + i), (uint8_t)toupper((unsigned char)ent->d_name[i]));
        }
        return true;
    }
    closedir(g_find_dir);
    g_find_dir = NULL;
    return false;
}

void dos_int21(DosCpu *cpu) {
    uint8_t ah = AH;
    dos_set_flag(cpu, FLAG_CF, false);

    switch (ah) {
    case 0x09: { /* Write $-terminated string to stdout */
        uint16_t off = DX;
        for (int i = 0; i < 4096; i++) {
            uint8_t c = dos_r8(cpu, DS, (uint16_t)(off + i));
            if (c == '$') break;
            putchar((int)c);
        }
        fflush(stdout);
        break;
    }
    case 0x0E: /* Select default drive */
        AL = 26;
        break;
    case 0x19: /* Get current default drive */
        AL = 2; /* C: */
        break;
    case 0x1A: /* Set DTA */
        g_dta_seg = DS;
        g_dta_off = DX;
        break;
    case 0x25: { /* Set interrupt vector AL = DS:DX */
        if (getenv("KEEN4_TRACE")) fprintf(stderr, "[trace] INT 21h setvect 0x%02X -> %04X:%04X (rel %04X:%04X)\n", AL, DS, DX, (uint16_t)(DS - cpu->load_seg), DX);
        uint16_t vec = (uint16_t)AL * 4u;
        dos_w16(cpu, 0, vec, DX);
        dos_w16(cpu, 0, (uint16_t)(vec + 2u), DS);
        break;
    }
    case 0x2A: { /* Get system date */
        time_t t = time(NULL);
        struct tm *tm = localtime(&t);
        if (tm) {
            CX = (uint16_t)(tm->tm_year + 1900);
            DH = (uint8_t)(tm->tm_mon + 1);
            DL = (uint8_t)tm->tm_mday;
            AL = (uint8_t)tm->tm_wday;
        }
        break;
    }
    case 0x2C: { /* Get system time */
        time_t t = time(NULL);
        struct tm *tm = localtime(&t);
        if (tm) {
            CH = (uint8_t)tm->tm_hour;
            CL = (uint8_t)tm->tm_min;
            DH = (uint8_t)tm->tm_sec;
            DL = 0;
        }
        break;
    }
    case 0x30: /* Get DOS version */
        AL = 5;
        AH = 0;
        BX = 0;
        CX = 0;
        break;
    case 0x35: { /* Get interrupt vector AL -> ES:BX */
        uint16_t vec = (uint16_t)AL * 4u;
        BX = dos_r16(cpu, 0, vec);
        ES = dos_r16(cpu, 0, (uint16_t)(vec + 2u));
        break;
    }
    case 0x3C: { /* Create or truncate file DS:DX */
        char dos_name[256], host_path[512];
        read_dos_asciiz(cpu, DS, DX, dos_name, sizeof(dos_name));
        resolve_dos_path(dos_name, host_path, sizeof(host_path), true);
        int fd = open(host_path, O_RDWR | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 5; /* Access denied */
            break;
        }
        int h = -1;
        for (int i = 5; i < MAX_DOS_HANDLES; i++) {
            if (!g_handles[i].used) { h = i; break; }
        }
        if (h < 0) {
            close(fd);
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 4; /* Too many open files */
            break;
        }
        g_handles[h].used = true;
        g_handles[h].fd = fd;
        snprintf(g_handles[h].path, sizeof(g_handles[h].path), "%s", host_path);
        AX = (uint16_t)h;
        break;
    }
    case 0x3D: { /* Open existing file DS:DX, mode AL */
        char dos_name[256], host_path[512];
        read_dos_asciiz(cpu, DS, DX, dos_name, sizeof(dos_name));
        if (getenv("KEEN4_TRACE")) fprintf(stderr, "[trace] INT 21h open '%s'\n", dos_name);
        if (!resolve_dos_path(dos_name, host_path, sizeof(host_path), false)) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 2; /* File not found */
            break;
        }
        int mode = AL & 3;
        int flags = (mode == 0) ? O_RDONLY : (mode == 1 ? O_WRONLY : O_RDWR);
        int fd = open(host_path, flags);
        if (fd < 0 && mode != 0) {
            fd = open(host_path, O_RDONLY);
        }
        if (fd < 0) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 2;
            break;
        }
        int h = -1;
        for (int i = 5; i < MAX_DOS_HANDLES; i++) {
            if (!g_handles[i].used) { h = i; break; }
        }
        if (h < 0) {
            close(fd);
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 4;
            break;
        }
        g_handles[h].used = true;
        g_handles[h].fd = fd;
        snprintf(g_handles[h].path, sizeof(g_handles[h].path), "%s", host_path);
        AX = (uint16_t)h;
        break;
    }
    case 0x3E: { /* Close file handle BX */
        if (BX >= 5 && BX < MAX_DOS_HANDLES && g_handles[BX].used) {
            close(g_handles[BX].fd);
            g_handles[BX].used = false;
            g_handles[BX].fd = -1;
        } else if (BX >= MAX_DOS_HANDLES) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 6;
        }
        break;
    }
    case 0x3F: { /* Read CX bytes from handle BX to DS:DX */
        if (BX >= MAX_DOS_HANDLES || !g_handles[BX].used || g_handles[BX].fd < 0) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 6;
            break;
        }
        uint8_t *tmp = (uint8_t *)malloc(CX ? CX : 1);
        if (!tmp) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 8;
            break;
        }
        ssize_t n = read(g_handles[BX].fd, tmp, CX);
        if (n < 0) {
            free(tmp);
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 5;
            break;
        }
        for (ssize_t i = 0; i < n; i++) {
            dos_w8(cpu, DS, (uint16_t)(DX + i), tmp[i]);
        }
        free(tmp);
        AX = (uint16_t)n;
        break;
    }
    case 0x40: { /* Write CX bytes from DS:DX to handle BX */
        if (BX >= MAX_DOS_HANDLES || !g_handles[BX].used) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 6;
            break;
        }
        if (BX == 1 || BX == 2) {
            FILE *out = (BX == 2) ? stderr : stdout;
#ifdef __ORBIS__
            char lbuf[256];
            size_t ln = CX < sizeof(lbuf) - 1 ? CX : sizeof(lbuf) - 1;
            for (size_t i = 0; i < ln; i++) lbuf[i] = (char)dos_r8(cpu, DS, (uint16_t)(DX + i));
            lbuf[ln] = '\0';
            if (ln > 0) ps4_trace(lbuf);
#endif
            for (uint16_t i = 0; i < CX; i++) {
                fputc((int)dos_r8(cpu, DS, (uint16_t)(DX + i)), out);
            }
            fflush(out);
            AX = CX;
            break;
        }
        if (g_handles[BX].fd < 0) {
            AX = CX;
            break;
        }
        uint8_t *tmp = (uint8_t *)malloc(CX ? CX : 1);
        if (!tmp) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 8;
            break;
        }
        for (uint16_t i = 0; i < CX; i++) {
            tmp[i] = dos_r8(cpu, DS, (uint16_t)(DX + i));
        }
        ssize_t n = write(g_handles[BX].fd, tmp, CX);
        free(tmp);
        if (n < 0) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 5;
            break;
        }
        AX = (uint16_t)n;
        break;
    }
    case 0x41: { /* Delete file DS:DX */
        char dos_name[256], host_path[512];
        read_dos_asciiz(cpu, DS, DX, dos_name, sizeof(dos_name));
        if (resolve_dos_path(dos_name, host_path, sizeof(host_path), false)) {
            unlink(host_path);
        }
        break;
    }
    case 0x42: { /* Lseek handle BX, offset CX:DX, origin AL */
        if (BX >= MAX_DOS_HANDLES || !g_handles[BX].used || g_handles[BX].fd < 0) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 6;
            break;
        }
        int whence = (AL == 0) ? SEEK_SET : (AL == 1 ? SEEK_CUR : SEEK_END);
        int32_t offset = (int32_t)(((uint32_t)CX << 16) | (uint32_t)DX);
        off_t pos = lseek(g_handles[BX].fd, (off_t)offset, whence);
        if (pos < 0) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 1;
            break;
        }
        AX = (uint16_t)((uint32_t)pos & 0xFFFFu);
        DX = (uint16_t)(((uint32_t)pos >> 16) & 0xFFFFu);
        break;
    }
    case 0x43: { /* Get/Set file attributes */
        if (AL == 0) {
            char dos_name[256], host_path[512];
            read_dos_asciiz(cpu, DS, DX, dos_name, sizeof(dos_name));
            if (resolve_dos_path(dos_name, host_path, sizeof(host_path), false)) {
                CX = 0x20;
            } else {
                dos_set_flag(cpu, FLAG_CF, true);
                AX = 2;
            }
        }
        break;
    }
    case 0x44: { /* IOCTL */
        if (AL == 0x00) { /* Get device info */
            if (BX <= 2) DX = 0x0080; /* character device */
            else DX = 0x0000;         /* regular file */
        }
        break;
    }
    case 0x47: /* Get current directory */
        dos_w8(cpu, DS, SI, 0);
        AX = 0x0100;
        break;
    case 0x48: { /* Allocate BX paragraphs */
        uint16_t largest = 0;
        uint16_t seg = mem_alloc(BX, &largest);
        if (seg == 0) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 8; /* Insufficient memory */
            BX = largest;
        } else {
            AX = seg;
        }
        break;
    }
    case 0x49: { /* Free memory block ES */
        if (!mem_free(ES)) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 9;
        }
        break;
    }
    case 0x4A: { /* Resize memory block ES to BX paragraphs */
        uint16_t avail = 0;
        if (!mem_resize(ES, BX, &avail)) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 8;
            BX = avail;
        }
        break;
    }
    case 0x4C: /* Terminate with return code AL */
#ifdef __ORBIS__
        {
            char msg[64];
            snprintf(msg, sizeof(msg), "[dos] INT 21h AH=4Ch exit code=%u", (unsigned)AL);
            ps4_trace(msg);
        }
#endif
        cpu->halted = true;
        cpu->exit_code = AL;
        break;
    case 0x4E: { /* FindFirst DS:DX */
        char dos_name[256];
        read_dos_asciiz(cpu, DS, DX, dos_name, sizeof(dos_name));
        const char *p = dos_name;
        if (p[0] && p[1] == ':') p += 2;
        const char *slash = strrchr(p, '\\');
        if (slash) p = slash + 1;
        slash = strrchr(p, '/');
        if (slash) p = slash + 1;
        snprintf(g_find_pattern, sizeof(g_find_pattern), "%s", p);
        if (g_find_dir) closedir(g_find_dir);
        g_find_dir = opendir(g_data_dir);
        if (!fill_next_find(cpu)) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 18; /* No more files */
        }
        break;
    }
    case 0x4F: { /* FindNext */
        if (!fill_next_find(cpu)) {
            dos_set_flag(cpu, FLAG_CF, true);
            AX = 18;
        }
        break;
    }
    case 0x51:
    case 0x62: /* Get PSP segment */
        BX = cpu->psp_seg;
        break;
    default:
        /* Unhandled DOS function: succeed quietly with CF=0 */
        break;
    }
}

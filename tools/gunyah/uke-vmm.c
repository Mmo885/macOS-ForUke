// SPDX-License-Identifier: BSD-2-Clause-Patent
// Userspace Gunyah VMM for macOS 27.3 on Xiaomi Pad 7 (uke, SM7675).
// Supports:
//   - info:     query UkeGunyahService capabilities
//   - selftest: run built-in 112-byte ARM64 SHM console payload
//   - run:      run raw ARM64 payload with live PL011 UART MMIO emulation (0x09000000)
//   - linux:    boot an ARM64 Linux Image (+ optional initramfs) with interactive PL011 console
//
// Build on tablet:
//   clang -O2 -Wall -Wextra -framework IOKit -framework CoreFoundation uke-vmm.c -o /usr/local/bin/uke-vmm
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <signal.h>
#include <errno.h>
#include "uke_hv.h"

#define PL011_BASE 0x09000000ULL
#define PL011_SIZE 0x1000ULL
#define UART8250_BASE 0x09001000ULL
#define UART8250_SIZE 0x100ULL

static volatile sig_atomic_t g_stop_requested = 0;
static struct termios g_orig_termios;
static int g_termios_saved = 0;

static void restore_tty(void) {
    if (g_termios_saved) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_orig_termios);
        g_termios_saved = 0;
    }
    int fl = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (fl >= 0) fcntl(STDIN_FILENO, F_SETFL, fl & ~O_NONBLOCK);
}

static void on_signal(int sig) {
    (void)sig;
    g_stop_requested = 1;
}

static void setup_raw_tty(void) {
    if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &g_orig_termios) == 0) {
        g_termios_saved = 1;
        atexit(restore_tty);
        struct termios raw = g_orig_termios;
        cfmakeraw(&raw);
        raw.c_oflag |= OPOST | ONLCR;
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    }
    int fl = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (fl >= 0) fcntl(STDIN_FILENO, F_SETFL, fl | O_NONBLOCK);
}

// ---------- Minimal PL011 + NS16550A UART emulators ----------
typedef struct {
    uint32_t cr;
    uint32_t lcr_h;
    uint32_t ibrd;
    uint32_t fbrd;
    uint32_t imsc;
    uint32_t ifls;
    // 16550A state (IPA 0x09001000, poll-mode compatible with irq=0 in Linux 8250!)
    uint8_t  u8_ier;
    uint8_t  u8_fcr;
    uint8_t  u8_lcr;
    uint8_t  u8_mcr;
    uint8_t  u8_scr;
    uint8_t  u8_dll;
    uint8_t  u8_dlm;
    uint8_t  rx_buf[256];
    unsigned rx_head;
    unsigned rx_tail;
    int      esc_pending; // Ctrl-A prefix
    uint64_t tx_bytes;
    uint64_t rx_bytes;
} pl011_t;

static void pl011_poll_stdin(pl011_t *u) {
    uint8_t tmp[32];
    ssize_t n = read(STDIN_FILENO, tmp, sizeof(tmp));
    if (n <= 0) return;
    for (ssize_t i = 0; i < n; ++i) {
        uint8_t c = tmp[i];
        if (u->esc_pending) {
            u->esc_pending = 0;
            if (c == 'x' || c == 'X') {
                g_stop_requested = 1;
                return;
            }
            // Ctrl-A a -> send literal Ctrl-A
            if (c != 'a' && c != 0x01) {
                unsigned next = (u->rx_head + 1u) & 255u;
                if (next != u->rx_tail) { u->rx_buf[u->rx_head] = 0x01; u->rx_head = next; }
            }
        } else if (c == 0x01 && g_termios_saved) {
            u->esc_pending = 1;
            continue;
        }
        unsigned next = (u->rx_head + 1u) & 255u;
        if (next != u->rx_tail) {
            u->rx_buf[u->rx_head] = c;
            u->rx_head = next;
        }
    }
}

static uint64_t pl011_read(pl011_t *u, uint64_t off) {
    static const uint8_t kIds[8] = {0x11, 0x10, 0x14, 0x00, 0x0d, 0xf0, 0x05, 0xb1};
    pl011_poll_stdin(u);
    switch (off) {
    case 0x000: // UARTDR
        if (u->rx_head != u->rx_tail) {
            uint8_t c = u->rx_buf[u->rx_tail];
            u->rx_tail = (u->rx_tail + 1u) & 255u;
            u->rx_bytes++;
            return c;
        }
        return 0;
    case 0x004: return 0; // UARTRSR
    case 0x018: { // UARTFR: TXFE(0x80) always ready; RXFE(0x10) if empty
        uint32_t fr = 0x80u;
        if (u->rx_head == u->rx_tail) fr |= 0x10u;
        return fr;
    }
    case 0x024: return u->ibrd;
    case 0x028: return u->fbrd;
    case 0x02c: return u->lcr_h;
    case 0x030: return u->cr;
    case 0x034: return u->ifls;
    case 0x038: return u->imsc;
    case 0x03c: return (u->rx_head != u->rx_tail) ? 0x10u : 0u; // RIS
    case 0x040: return ((u->rx_head != u->rx_tail) ? 0x10u : 0u) & u->imsc; // MIS
    default:
        if (off >= 0xfe0 && off <= 0xffc && (off & 3u) == 0) {
            return kIds[(off - 0xfe0) >> 2];
        }
        return 0;
    }
}

static void pl011_write(pl011_t *u, uint64_t off, uint64_t val) {
    switch (off) {
    case 0x000: { // UARTDR
        uint8_t c = (uint8_t)(val & 0xffu);
        (void)write(STDOUT_FILENO, &c, 1);
        u->tx_bytes++;
        break;
    }
    case 0x024: u->ibrd  = (uint32_t)val; break;
    case 0x028: u->fbrd  = (uint32_t)val; break;
    case 0x02c: u->lcr_h = (uint32_t)val; break;
    case 0x030: u->cr    = (uint32_t)val; break;
    case 0x034: u->ifls  = (uint32_t)val; break;
    case 0x038: u->imsc  = (uint32_t)val; break;
    default: break;
    }
}

static uint64_t uart8250_read(pl011_t *u, uint64_t off) {
    pl011_poll_stdin(u);
    switch (off & 7ULL) {
    case 0: // RBR or DLL
        if (u->u8_lcr & 0x80u) return u->u8_dll;
        if (u->rx_head != u->rx_tail) {
            uint8_t c = u->rx_buf[u->rx_tail];
            u->rx_tail = (u->rx_tail + 1u) & 255u;
            u->rx_bytes++;
            return c;
        }
        return 0;
    case 1: // IER or DLM
        return (u->u8_lcr & 0x80u) ? u->u8_dlm : u->u8_ier;
    case 2: { // IIR
        uint8_t fifo = (u->u8_fcr & 1u) ? 0xc0u : 0x00u;
        if (u->rx_head != u->rx_tail && (u->u8_ier & 1u)) return fifo | 0x04u;
        return fifo | 0x01u;
    }
    case 3: return u->u8_lcr;
    case 4: return u->u8_mcr;
    case 5: { // LSR: THRE(0x20) | TEMT(0x40), plus DR(0x01) if RX available
        uint8_t lsr = 0x60u;
        if (u->rx_head != u->rx_tail) lsr |= 0x01u;
        return lsr;
    }
    case 6: return 0xb0u; // MSR: DCD | DSR | CTS
    case 7: return u->u8_scr;
    default: return 0;
    }
}

static void uart8250_write(pl011_t *u, uint64_t off, uint64_t val) {
    uint8_t v = (uint8_t)(val & 0xffu);
    switch (off & 7ULL) {
    case 0: // THR or DLL
        if (u->u8_lcr & 0x80u) {
            u->u8_dll = v;
        } else {
            (void)write(STDOUT_FILENO, &v, 1);
            u->tx_bytes++;
        }
        break;
    case 1:
        if (u->u8_lcr & 0x80u) u->u8_dlm = v;
        else u->u8_ier = v;
        break;
    case 2: u->u8_fcr = v; break;
    case 3: u->u8_lcr = v; break;
    case 4: u->u8_mcr = v; break;
    case 7: u->u8_scr = v; break;
    default: break;
    }
}

// ---------- Minimal FDT builder for Linux Guest on Gunyah ----------
static inline void wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8)  & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static size_t align4(size_t v) { return (v + 3u) & ~3u; }

typedef struct {
    uint8_t *buf;
    size_t   pos;
    size_t   cap;
    char     strs[1024];
    size_t   str_len;
} fdt_builder_t;

static uint32_t fdt_add_str(fdt_builder_t *b, const char *s) {
    size_t n = strlen(s) + 1;
    // Reuse existing string if present
    size_t off = 0;
    while (off < b->str_len) {
        size_t l = strlen(b->strs + off) + 1;
        if (l == n && memcmp(b->strs + off, s, n) == 0) return (uint32_t)off;
        off += l;
    }
    uint32_t res = (uint32_t)b->str_len;
    if (b->str_len + n <= sizeof(b->strs)) {
        memcpy(b->strs + b->str_len, s, n);
        b->str_len += n;
    }
    return res;
}

static void fdt_u32(fdt_builder_t *b, uint32_t v) {
    if (b->pos + 4 <= b->cap) wr_be32(b->buf + b->pos, v);
    b->pos += 4;
}

static void fdt_begin(fdt_builder_t *b, const char *name) {
    fdt_u32(b, 1u); // FDT_BEGIN_NODE
    size_t n = strlen(name) + 1;
    size_t pad = align4(n);
    if (b->pos + pad <= b->cap) {
        memset(b->buf + b->pos, 0, pad);
        memcpy(b->buf + b->pos, name, n);
    }
    b->pos += pad;
}

static void fdt_end(fdt_builder_t *b) { fdt_u32(b, 2u); }

static void fdt_prop(fdt_builder_t *b, const char *name, const void *val, uint32_t len) {
    uint32_t soff = fdt_add_str(b, name);
    fdt_u32(b, 3u); // FDT_PROP
    fdt_u32(b, len);
    fdt_u32(b, soff);
    size_t pad = align4(len);
    if (b->pos + pad <= b->cap) {
        memset(b->buf + b->pos, 0, pad);
        if (len > 0) memcpy(b->buf + b->pos, val, len);
    }
    b->pos += pad;
}

static void fdt_prop_u32(fdt_builder_t *b, const char *name, uint32_t v) {
    uint8_t d[4]; wr_be32(d, v);
    fdt_prop(b, name, d, 4);
}

static void fdt_prop_u64(fdt_builder_t *b, const char *name, uint64_t v) {
    uint8_t d[8];
    wr_be32(d + 0, (uint32_t)(v >> 32));
    wr_be32(d + 4, (uint32_t)(v & 0xffffffffu));
    fdt_prop(b, name, d, 8);
}

static void fdt_prop_reg2x2(fdt_builder_t *b, const char *name, uint64_t addr, uint64_t sz) {
    uint8_t d[16];
    wr_be32(d + 0,  (uint32_t)(addr >> 32));
    wr_be32(d + 4,  (uint32_t)(addr & 0xffffffffu));
    wr_be32(d + 8,  (uint32_t)(sz >> 32));
    wr_be32(d + 12, (uint32_t)(sz & 0xffffffffu));
    fdt_prop(b, name, d, 16);
}

static void fdt_prop_str(fdt_builder_t *b, const char *name, const char *s) {
    fdt_prop(b, name, s, (uint32_t)(strlen(s) + 1));
}

static size_t build_linux_fdt(uint8_t *out, size_t max_len,
                              uint64_t ipa_base, uint64_t ram_size,
                              uint64_t shm_ipa, uint64_t shm_size,
                              uint64_t initrd_start, uint64_t initrd_end,
                              const char *bootargs) {
    if (max_len < 4096) return 0;
    memset(out, 0, max_len);
    fdt_builder_t b = {out, 56u, max_len, {0}, 0};

    fdt_begin(&b, "");
        fdt_prop_u32(&b, "#address-cells", 2u);
        fdt_prop_u32(&b, "#size-cells", 2u);
        fdt_prop_str(&b, "compatible", "linux,dummy-virt");
        fdt_prop_u32(&b, "interrupt-parent", 1u);

        fdt_begin(&b, "memory");
            fdt_prop_str(&b, "device_type", "memory");
            fdt_prop_reg2x2(&b, "reg", ipa_base, ram_size);
        fdt_end(&b);

        fdt_begin(&b, "interrupt-controller");
            fdt_prop_u32(&b, "phandle", 1u);
            fdt_prop_str(&b, "compatible", "arm,gic-v3");
            fdt_prop(&b, "interrupt-controller", NULL, 0);
            fdt_prop_u32(&b, "#interrupt-cells", 3u);
        fdt_end(&b);

        fdt_begin(&b, "cpus");
            fdt_prop_u32(&b, "#address-cells", 1u);
            fdt_prop_u32(&b, "#size-cells", 0u);
            fdt_begin(&b, "cpu@0");
                fdt_prop_str(&b, "device_type", "cpu");
                fdt_prop_str(&b, "compatible", "arm,armv8");
                fdt_prop_u32(&b, "reg", 0u);
                fdt_prop_str(&b, "enable-method", "psci");
            fdt_end(&b);
        fdt_end(&b);

        fdt_begin(&b, "timer");
            fdt_prop_str(&b, "compatible", "arm,armv8-timer");
            uint8_t tirq[48];
            const uint32_t tvals[12] = {
                1u, 13u, 0xf04u,
                1u, 14u, 0xf04u,
                1u, 11u, 0xf04u,
                1u, 10u, 0xf04u,
            };
            for (int ti = 0; ti < 12; ++ti) wr_be32(tirq + ti * 4, tvals[ti]);
            fdt_prop(&b, "interrupts", tirq, sizeof(tirq));
            fdt_prop(&b, "always-on", NULL, 0);
        fdt_end(&b);

        fdt_begin(&b, "psci");
            fdt_prop_str(&b, "compatible", "arm,psci-1.0");
            fdt_prop_str(&b, "method", "hvc");
        fdt_end(&b);

        fdt_begin(&b, "serial@9000000");
            fdt_prop_str(&b, "compatible", "ns16550a");
            fdt_prop_reg2x2(&b, "reg", PL011_BASE, 0x100ULL);
            fdt_prop_u32(&b, "reg-shift", 2u);
            fdt_prop_u32(&b, "reg-io-width", 4u);
            fdt_prop_u32(&b, "clock-frequency", 1843200u);
            fdt_prop_str(&b, "status", "okay");
        fdt_end(&b);

        fdt_begin(&b, "gunyah-vm-config");
            fdt_prop_str(&b, "image-name", "uke-linux");
            fdt_prop_str(&b, "vm-type", "aarch64-guest");
            fdt_prop_str(&b, "os-type", "linux");
            fdt_prop_u64(&b, "kernel-entry-offset", 0ULL);
            fdt_begin(&b, "memory");
                fdt_prop_u32(&b, "#address-cells", 2u);
                fdt_prop_u32(&b, "#size-cells", 2u);
                fdt_prop_u64(&b, "base-address", ipa_base);
                fdt_prop_u64(&b, "size-min", ram_size);
                fdt_prop_u64(&b, "size-max", ram_size);
            fdt_end(&b);
            fdt_begin(&b, "vcpus");
                fdt_prop_str(&b, "affinity", "proxy");
                fdt_prop_str(&b, "config", "/cpus");
                fdt_prop_u32(&b, "sched-timeslice", 5000u);
                fdt_prop_u32(&b, "sched-priority", 0xffffffffu);
            fdt_end(&b);
        fdt_end(&b);

        fdt_begin(&b, "reserved-memory");
            fdt_prop_u32(&b, "#address-cells", 2u);
            fdt_prop_u32(&b, "#size-cells", 2u);
            fdt_prop(&b, "ranges", NULL, 0);
            char shm_name[32];
            snprintf(shm_name, sizeof(shm_name), "shm@%llx", (unsigned long long)shm_ipa);
            fdt_begin(&b, shm_name);
                fdt_prop_u32(&b, "qcom,label", UKE_GUNYAH_SHM_LABEL);
                fdt_prop_reg2x2(&b, "reg", shm_ipa, shm_size);
            fdt_end(&b);
        fdt_end(&b);

        fdt_begin(&b, "chosen");
            if (bootargs && bootargs[0]) fdt_prop_str(&b, "bootargs", bootargs);
            fdt_prop_str(&b, "stdout-path", "/serial@9000000");
            if (initrd_end > initrd_start) {
                fdt_prop_u64(&b, "linux,initrd-start", initrd_start);
                fdt_prop_u64(&b, "linux,initrd-end", initrd_end);
            }
        fdt_end(&b);
    fdt_end(&b);
    fdt_u32(&b, 9u); // FDT_END

    uint32_t off_struct = 56u;
    uint32_t sz_struct  = (uint32_t)(b.pos - off_struct);
    uint32_t off_strs   = off_struct + sz_struct;
    if (off_strs + b.str_len > max_len) return 0;
    memcpy(out + off_strs, b.strs, b.str_len);
    uint32_t total = (uint32_t)align4(off_strs + b.str_len);

    wr_be32(out + 0,  0xd00dfeedU);
    wr_be32(out + 4,  total);
    wr_be32(out + 8,  off_struct);
    wr_be32(out + 12, off_strs);
    wr_be32(out + 16, 40u); // off_mem_rsvmap
    wr_be32(out + 20, 17u); // version
    wr_be32(out + 24, 16u); // last_comp_version
    wr_be32(out + 28, 0u);  // boot_cpuid_phys
    wr_be32(out + 32, (uint32_t)b.str_len);
    wr_be32(out + 36, sz_struct);
    return total;
}

// Verified 112-byte 8-byte-aligned ARM64 selftest Guest payload
static const uint32_t kSelftestStub[28] = {
    0xd2b00403u, 0x58000262u, 0xf9000062u, 0xf9000460u,
    0x528002e4u, 0xb9001064u, 0xb900147fu, 0x580001e4u,
    0x58000205u, 0x58000226u, 0xf9001064u, 0xf9001465u,
    0xf9001866u, 0xd50b7e23u, 0xd5033f9fu, 0x52800100u,
    0x72b08000u, 0xd4000002u, 0x14000000u, 0xd503201fu,
    0x1337c0deu, 0xcafebabeu, 0x6c6c6548u, 0x7266206fu,
    0x47206d6fu, 0x61796e75u, 0x4c452068u, 0x000a2131u,
};

static int cmd_info(void) {
    io_connect_t conn = IO_OBJECT_NULL;
    kern_return_t kr = uke_hv_open(&conn);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "uke-vmm: open %s failed: 0x%x\n", UKE_GUNYAH_SERVICE_NAME, kr);
        return 1;
    }
    uke_hv_caps_t caps = {0};
    kr = uke_hv_get_caps(conn, &caps);
    IOServiceClose(conn);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "uke-vmm: GET_CAPS failed: 0x%x\n", kr);
        return 1;
    }
    printf("UkeGunyahService:\n");
    printf("  ready     = %llu (flags=0x%llx)\n",
           (unsigned long long)caps.ready, (unsigned long long)caps.flags);
    printf("  api_info  = 0x%016llx (v=%u, 64=%u, var=%u)\n",
           (unsigned long long)caps.api_info,
           (unsigned)(caps.api_info & 0x3fffULL),
           (unsigned)((caps.api_info >> 15) & 1ULL),
           (unsigned)((caps.api_info >> 56) & 0xffULL));
    printf("  flags0    = 0x%016llx\n", (unsigned long long)caps.flags0);
    printf("  self_vmid = %llu\n", (unsigned long long)caps.self_vmid);
    printf("  max_ram   = %llu MiB\n", (unsigned long long)(caps.max_ram >> 20));
    return 0;
}

static uint8_t *read_file_all(const char *path, size_t *sz_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return NULL; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *sz_out = (size_t)sz;
    return buf;
}

static int run_vcpu_loop(uke_hv_vm_t *vm, uint64_t max_iters, int interactive, int verbose_mmio) {
    pl011_t uart;
    memset(&uart, 0, sizeof(uart));
    uart.cr = 0x301u;

    if (interactive) {
        signal(SIGINT, on_signal);
        signal(SIGTERM, on_signal);
        setup_raw_tty();
    }

    uint64_t in_d0 = 0, in_d1 = 0, in_d2 = 0;
    uint64_t iters = 0, mmio_r = 0, mmio_w = 0;
    uke_hv_vcpu_exit_t ex = {0};
    kern_return_t kr = KERN_SUCCESS;

    while (!g_stop_requested && (max_iters == 0 || iters < max_iters)) {
        iters++;
        kr = uke_hv_vcpu_run(vm, in_d0, in_d1, in_d2, &ex);
        in_d0 = in_d1 = in_d2 = 0;
        if (kr != KERN_SUCCESS || ex.hyp_err != 0) break;

        if (ex.state == UKE_GUNYAH_VCPU_READY) {
            continue;
        } else if (ex.state == UKE_GUNYAH_VCPU_MMIO_WRITE) {
            mmio_w++;
            uint64_t addr = ex.d0, sz = ex.d1, val = ex.d2;
            if (verbose_mmio && mmio_w <= 8) {
                fprintf(stderr, "  [mmio-w #%llu] addr=0x%llx sz=%llu val=0x%llx\n",
                        (unsigned long long)mmio_w, (unsigned long long)addr,
                        (unsigned long long)sz, (unsigned long long)val);
            }
            if (interactive && addr >= PL011_BASE && addr < PL011_BASE + 0x100ULL) {
                uart8250_write(&uart, (addr - PL011_BASE) >> 2, val);
            } else if (addr >= PL011_BASE && addr < PL011_BASE + PL011_SIZE) {
                pl011_write(&uart, addr - PL011_BASE, val);
            } else if (addr >= UART8250_BASE && addr < UART8250_BASE + UART8250_SIZE) {
                uart8250_write(&uart, addr - UART8250_BASE, val);
            }
            continue;
        } else if (ex.state == UKE_GUNYAH_VCPU_MMIO_READ) {
            mmio_r++;
            uint64_t addr = ex.d0, sz = ex.d1;
            uint64_t rval = 0;
            if (interactive && addr >= PL011_BASE && addr < PL011_BASE + 0x100ULL) {
                rval = uart8250_read(&uart, (addr - PL011_BASE) >> 2);
            } else if (addr >= PL011_BASE && addr < PL011_BASE + PL011_SIZE) {
                rval = pl011_read(&uart, addr - PL011_BASE);
            } else if (addr >= UART8250_BASE && addr < UART8250_BASE + UART8250_SIZE) {
                rval = uart8250_read(&uart, addr - UART8250_BASE);
            }
            if (verbose_mmio && mmio_r <= 8) {
                fprintf(stderr, "  [mmio-r #%llu] addr=0x%llx sz=%llu -> 0x%llx\n",
                        (unsigned long long)mmio_r, (unsigned long long)addr,
                        (unsigned long long)sz, (unsigned long long)rval);
            }
            in_d0 = rval;
            continue;
        } else if (ex.state == UKE_GUNYAH_VCPU_SLEEPING || ex.state == UKE_GUNYAH_VCPU_BLOCKED) {
            pl011_poll_stdin(&uart);
            usleep(1000);
            continue;
        } else {
            break;
        }
    }

    if (interactive) restore_tty();
    printf("\n[4] vcpu_run done: kr=0x%x hyp_err=%lld state=%llu iters=%llu mmio_r=%llu mmio_w=%llu uart_tx=%llu d0=0x%llx d1=0x%llx d2=0x%llx\n",
           kr, (long long)ex.hyp_err, (unsigned long long)ex.state,
           (unsigned long long)iters, (unsigned long long)mmio_r, (unsigned long long)mmio_w,
           (unsigned long long)uart.tx_bytes,
           (unsigned long long)ex.d0, (unsigned long long)ex.d1, (unsigned long long)ex.d2);
    return (kr == KERN_SUCCESS) ? 0 : 1;
}

static int run_payload(const void *payload, size_t payload_len,
                       const void *dtb, size_t dtb_len,
                       const void *initrd, size_t initrd_len,
                       const char *bootargs,
                       uint64_t mem_mb, uint64_t max_iters,
                       int is_linux, int verbose_mmio) {
    uke_hv_vm_t vm;
    uint8_t *auto_fdt = NULL;
    uint64_t ram_bytes = mem_mb * 1024ULL * 1024ULL;
    kern_return_t kr = uke_hv_vm_create(&vm, ram_bytes, UKE_GUNYAH_DEFAULT_SHM_SIZE,
                                        UKE_GUNYAH_DEFAULT_IPA_BASE);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "uke-vmm: CREATE_VM failed: 0x%x\n", kr);
        return 1;
    }
    printf("[1] VM created: vmid=%u ram=%llu MiB ipa=0x%llx shm_ipa=0x%llx (%llu B)\n",
           vm.vmid, (unsigned long long)(vm.ram_size >> 20),
           (unsigned long long)vm.ipa_base,
           (unsigned long long)vm.shm_ipa, (unsigned long long)vm.shm_size);

    kr = uke_hv_vm_map_shm(&vm);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "uke-vmm: map_shm failed: 0x%x\n", kr);
        goto cleanup;
    }
    printf("[2] SHM mapped in userspace: va=%p size=%llu\n",
           vm.shm_va, (unsigned long long)vm.shm_map_size);

    kr = uke_hv_vm_load(&vm, 0, payload, payload_len);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "uke-vmm: load payload (%zu B) failed: 0x%x\n", payload_len, kr);
        goto cleanup;
    }

    uint64_t initrd_start = 0, initrd_end = 0;
    uint64_t dtb_off = 0;

    if (is_linux) {
        // Place DTB in the top 1 MiB of Guest RAM; place initrd right below DTB (2 MiB aligned)
        dtb_off = vm.ram_size - 0x100000ULL;
        if (initrd && initrd_len > 0) {
            uint64_t rd_aligned = (initrd_len + 0xfffffULL) & ~0xfffffULL;
            if (dtb_off < rd_aligned + payload_len) {
                fprintf(stderr, "uke-vmm: RAM (%llu MiB) too small for Image (%zu B) + initrd (%zu B)\n",
                        (unsigned long long)(vm.ram_size >> 20), payload_len, initrd_len);
                kr = kIOReturnNoMemory;
                goto cleanup;
            }
            uint64_t rd_off = (dtb_off - rd_aligned) & ~0xfffULL;
            kr = uke_hv_vm_load(&vm, rd_off, initrd, initrd_len);
            if (kr != KERN_SUCCESS) {
                fprintf(stderr, "uke-vmm: load initrd failed: 0x%x\n", kr);
                goto cleanup;
            }
            initrd_start = vm.ipa_base + rd_off;
            initrd_end   = initrd_start + initrd_len;
            printf("    initrd loaded at IPA 0x%llx..0x%llx (%zu B)\n",
                   (unsigned long long)initrd_start, (unsigned long long)initrd_end, initrd_len);
        }
        if (!dtb) {
            auto_fdt = (uint8_t *)malloc(0x10000u);
            dtb_len = build_linux_fdt(auto_fdt, 0x10000u, vm.ipa_base, vm.ram_size,
                                      vm.shm_ipa, vm.shm_size,
                                      initrd_start, initrd_end, bootargs);
            dtb = auto_fdt;
        }
        kr = uke_hv_vm_load(&vm, dtb_off, dtb, dtb_len);
        if (kr != KERN_SUCCESS) {
            fprintf(stderr, "uke-vmm: load Linux DTB failed: 0x%x\n", kr);
            goto cleanup;
        }
    } else if (dtb && dtb_len > 0) {
        dtb_off = (vm.ram_size >= 0x200000ULL) ? (vm.ram_size - 0x100000ULL) : 0x100000ULL;
        kr = uke_hv_vm_load(&vm, dtb_off, dtb, dtb_len);
        if (kr != KERN_SUCCESS) {
            fprintf(stderr, "uke-vmm: load dtb failed: 0x%x\n", kr);
            goto cleanup;
        }
    }

    uint64_t err_stage = 0;
    kr = uke_hv_vm_start(&vm, dtb_off, dtb_len, 0, &err_stage);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "uke-vmm: START_VM failed: kr=0x%x stage=%llu err=%lld\n",
                kr, (unsigned long long)(err_stage >> 16),
                (long long)(int16_t)(err_stage & 0xffffu));
        goto cleanup;
    }
    printf("[3] VM started: vcpu_cap=0x%llx dtb_ipa=0x%llx shm_ipa=0x%llx\n",
           (unsigned long long)vm.vcpu_cap,
           (unsigned long long)vm.dtb_ipa,
           (unsigned long long)vm.shm_ipa);
    if (is_linux) {
        printf("--- Entering Gunyah Linux console (press Ctrl-A then X to exit) ---\n");
        fflush(stdout);
    }

    run_vcpu_loop(&vm, max_iters, is_linux, verbose_mmio);

    if (!is_linux && vm.shm_va) {
        __sync_synchronize();
        struct UkeGunyahShmConsole con;
        memcpy(&con, vm.shm_va, sizeof(con));
        printf("[5] SHM readback: magic=0x%016llx dtb_ipa=0x%016llx tx_len=%u status=%u\n",
               (unsigned long long)con.magic, (unsigned long long)con.dtb_ipa,
               con.tx_len, con.status);
        if (con.tx_len > 0 && con.tx_len <= sizeof(con.tx_buf)) {
            printf("    Guest console: %.*s", (int)con.tx_len, con.tx_buf);
            if (con.tx_buf[con.tx_len - 1] != '\n') putchar('\n');
        }
    }

cleanup:
    free(auto_fdt);
    {
        uint64_t mask = 0;
        int64_t last_err = 0;
        kern_return_t dkr = uke_hv_vm_destroy(&vm, &mask, &last_err);
        printf("[6] VM destroyed: kr=0x%x mask=0x%llx last_err=%lld\n",
               dkr, (unsigned long long)mask, (long long)last_err);
    }
    return (kr == KERN_SUCCESS) ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "info") == 0) {
        return cmd_info();
    }
    if (strcmp(argv[1], "selftest") == 0) {
        return run_payload(kSelftestStub, sizeof(kSelftestStub), NULL, 0, NULL, 0, NULL, 2, 32, 0, 0);
    }
    if ((strcmp(argv[1], "run") == 0 || strcmp(argv[1], "linux") == 0) && argc >= 3) {
        int is_linux = (strcmp(argv[1], "linux") == 0);
        const char *img_path = argv[2];
        const char *dtb_path = NULL;
        const char *initrd_path = NULL;
        const char *cmdline = "earlycon=uart8250,mmio32,0x09000000 console=ttyS0,115200n8 rdinit=/init";
        uint64_t mem_mb = is_linux ? 64 : 2;
        uint64_t max_iters = is_linux ? 0 : 64;
        int verbose_mmio = is_linux ? 0 : 1;

        for (int i = 3; i < argc; ++i) {
            if (strcmp(argv[i], "--mem-mb") == 0 && i + 1 < argc) {
                mem_mb = strtoull(argv[++i], NULL, 0);
            } else if (strcmp(argv[i], "--dtb") == 0 && i + 1 < argc) {
                dtb_path = argv[++i];
            } else if (strcmp(argv[i], "--initrd") == 0 && i + 1 < argc) {
                initrd_path = argv[++i];
            } else if (strcmp(argv[i], "--cmdline") == 0 && i + 1 < argc) {
                cmdline = argv[++i];
            } else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
                max_iters = strtoull(argv[++i], NULL, 0);
            } else if (strcmp(argv[i], "--verbose-mmio") == 0) {
                verbose_mmio = 1;
            }
        }
        size_t img_len = 0, dtb_len = 0, rd_len = 0;
        uint8_t *img = read_file_all(img_path, &img_len);
        if (!img) { fprintf(stderr, "uke-vmm: cannot read %s\n", img_path); return 1; }
        uint8_t *dtb = dtb_path ? read_file_all(dtb_path, &dtb_len) : NULL;
        uint8_t *rd  = initrd_path ? read_file_all(initrd_path, &rd_len) : NULL;
        if (dtb_path && !dtb) { fprintf(stderr, "uke-vmm: cannot read %s\n", dtb_path); free(img); return 1; }
        if (initrd_path && !rd) { fprintf(stderr, "uke-vmm: cannot read %s\n", initrd_path); free(img); free(dtb); return 1; }

        int rc = run_payload(img, img_len, dtb, dtb_len, rd, rd_len, cmdline, mem_mb, max_iters, is_linux, verbose_mmio);
        free(img); free(dtb); free(rd);
        return rc;
    }
    fprintf(stderr,
            "Usage:\n"
            "  %s info\n"
            "  %s selftest\n"
            "  %s run <payload.bin> [--mem-mb N] [--dtb file.dtb] [--iters N]\n"
            "  %s linux <Image> [--initrd initramfs.cpio.gz] [--mem-mb 32] [--cmdline \"...\"]\n",
            argv[0], argv[0], argv[0], argv[0]);
    return 1;
}

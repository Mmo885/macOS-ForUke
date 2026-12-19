// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared Kernel/Userspace ABI for UkeGunyahService (Gunyah EL2 hypervisor control plane on SM7675).
#ifndef UKE_GUNYAH_ABI_H
#define UKE_GUNYAH_ABI_H

#include <stdint.h>

#define UKE_GUNYAH_SERVICE_NAME     "UkeGunyahService"
#define UKE_GUNYAH_USERCLIENT_CLASS "UkeGunyahUserClient"

// IOUserClient externalMethod selectors
enum UkeGunyahSelector {
    kUkeGunyahSelGetCaps    = 0, // out[6]: ready, flags, api_info, flags0, self_vmid, max_ram
    kUkeGunyahSelCreateVm   = 1, // in[3]: ram_size, shm_size, ipa_base -> out[4]: vmid, ram_size, shm_ipa, shm_size
    kUkeGunyahSelLoadRegion = 2, // in[3]: guest_offset, user_addr, length
    kUkeGunyahSelStartVm    = 3, // in[3]: dtb_offset, dtb_size, entry_offset -> out[4]: vcpu_cap, err_stage, dtb_ipa, shm_ipa
    kUkeGunyahSelVcpuRun    = 4, // in[3]: d0, d1, d2 -> out[5]: hyp_err, state, d0, d1, d2
    kUkeGunyahSelDestroyVm  = 5, // out[2]: teardown_mask, last_rm_err
    kUkeGunyahSelCount      = 6,
};

// clientMemoryForType() memory types
enum UkeGunyahMemType {
    kUkeGunyahMemTypeShm = 0, // MEM_SHARE host+guest shared page(s)
};

// Defaults & limits
#define UKE_GUNYAH_DEFAULT_IPA_BASE  0x80000000ULL
#define UKE_GUNYAH_DEFAULT_RAM_SIZE  (2ULL * 1024ULL * 1024ULL)
#define UKE_GUNYAH_MAX_RAM_SIZE      (256ULL * 1024ULL * 1024ULL)
#define UKE_GUNYAH_DEFAULT_SHM_SIZE  16384ULL
#define UKE_GUNYAH_MAX_SHM_SIZE      (256ULL * 1024ULL)
#define UKE_GUNYAH_SHM_LABEL         0x53484d31u // "SHM1"

// Gunyah vCPU states returned by kGhVcpuRun (a1)
#define UKE_GUNYAH_VCPU_READY        0ULL
#define UKE_GUNYAH_VCPU_SLEEPING     1ULL
#define UKE_GUNYAH_VCPU_POWERED_OFF  2ULL
#define UKE_GUNYAH_VCPU_BLOCKED      3ULL
#define UKE_GUNYAH_VCPU_MMIO_READ    4ULL
#define UKE_GUNYAH_VCPU_MMIO_WRITE   5ULL

// Start stage codes packed into err_stage = (stage << 16) | (err & 0xffff)
enum UkeGunyahStartStage {
    kUkeGunyahStageOk         = 0,
    kUkeGunyahStageFdt        = 1,
    kUkeGunyahStageScmMain    = 2,
    kUkeGunyahStageMemLend    = 3,
    kUkeGunyahStageScmShm     = 4,
    kUkeGunyahStageMemShare   = 5,
    kUkeGunyahStageConfigImg  = 6,
    kUkeGunyahStageVmInit     = 7,
    kUkeGunyahStageGetHypRes  = 8,
    kUkeGunyahStageVmStart    = 9,
};

// Optional convention for the MEM_SHARE page used by uke-vmm console payloads:
//   +0x00: uint64_t magic   (Guest writes 0xCAFEBABE1337C0DE)
//   +0x08: uint64_t dtb_ipa (Guest writes entry x0)
//   +0x10: uint32_t tx_len  (Number of valid ASCII bytes written to tx_buf)
//   +0x14: uint32_t status  (Guest status / exit code)
//   +0x20: char     tx_buf[3968]
struct UkeGunyahShmConsole {
    uint64_t magic;
    uint64_t dtb_ipa;
    uint32_t tx_len;
    uint32_t status;
    uint64_t reserved;
    char     tx_buf[3968];
};

#define UKE_GUNYAH_MAGIC 0xcafebabe1337c0deULL

#endif // UKE_GUNYAH_ABI_H

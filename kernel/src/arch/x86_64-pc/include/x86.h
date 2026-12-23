#ifndef X86_H
#define X86_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CPUID_1C_SSE3 (1U << 0)
#define CPUID_1C_PCLMUL (1U << 1)
#define CPUID_1C_DTES64 (1U << 2)
#define CPUID_1C_MONITOR (1U << 3)
#define CPUID_1C_DS_CPL (1U << 4)
#define CPUID_1C_VMX (1U << 5)
#define CPUID_1C_SMX (1U << 6)
#define CPUID_1C_EST (1U << 7)
#define CPUID_1C_TM2 (1U << 8)
#define CPUID_1C_SSSE3 (1U << 9)
#define CPUID_1C_CID (1U << 10)
#define CPUID_1C_SDBG (1U << 11)
#define CPUID_1C_FMA (1U << 12)
#define CPUID_1C_CX16 (1U << 13)
#define CPUID_1C_XTPR (1U << 14)
#define CPUID_1C_PDCM (1U << 15)
#define CPUID_1C_PCID (1U << 17)
#define CPUID_1C_DCA (1U << 18)
#define CPUID_1C_SSE4_1 (1U << 19
#define CPUID_1C_SSE4_2 (1U << 20)
#define CPUID_1C_X2APIC (1U << 21)
#define CPUID_1C_MOVBE (1U << 22)
#define CPUID_1C_POPCNT (1U << 23)
#define CPUID_1C_TSC (1U << 24)
#define CPUID_1C_AES (1U << 25)
#define CPUID_1C_XSAVE (1U << 26)
#define CPUID_1C_OSXSAVE (1U << 27)
#define CPUID_1C_AVX (1U << 28)
#define CPUID_1C_F16C (1U << 29)
#define CPUID_1C_RDRAND (1U << 30)
#define CPUID_1C_HYPERVISOR (1U << 31)

#define CPUID_1D_FPU (1U << 0)
#define CPUID_1D_VME (1U << 1)
#define CPUID_1D_DE (1U << 2)
#define CPUID_1D_PSE (1U << 3)
#define CPUID_1D_TSC (1U << 4)
#define CPUID_1D_MSR (1U << 5)
#define CPUID_1D_PAE (1U << 6)
#define CPUID_1D_MCE (1U << 7)
#define CPUID_1D_CX8 (1U << 8)
#define CPUID_1D_APIC (1U << 9)
#define CPUID_1D_SEP (1U << 11)
#define CPUID_1D_MTRR (1U << 12)
#define CPUID_1D_PGE (1U << 13)
#define CPUID_1D_MCA (1U << 14)
#define CPUID_1D_CMOV (1U << 15)
#define CPUID_1D_PAT (1U << 16)
#define CPUID_1D_PSE36 (1U << 17)
#define CPUID_1D_PSN (1U << 18)
#define CPUID_1D_CLFLUSH (1U << 19)
#define CPUID_1D_DS (1U << 21)
#define CPUID_1D_ACPI (1U << 22)
#define CPUID_1D_MMX (1U << 23)
#define CPUID_1D_FXSR (1U << 24)
#define CPUID_1D_SSE (1U << 25)
#define CPUID_1D_SSE2 (1U << 26)
#define CPUID_1D_SS (1U << 27)
#define CPUID_1D_HTT (1U << 28)
#define CPUID_1D_TM (1U << 29)
#define CPUID_1D_IA64 (1U << 30)
#define CPUID_1D_PBE (1U << 31

#define CPUID_7B_FSGSBASE (1U << 0)
#define CPUID_7B_SGX (1U << 2)
#define CPUID_7B_BMI (1U << 3)
#define CPUID_7B_HLE (1U << 4)
#define CPUID_7B_AVX2 (1U << 5)
#define CPUID_7B_SMEP (1U << 7)
#define CPUID_7B_BMI2 (1U << 8)
#define CPUID_7B_RTM (1U << 11)
#define CPUID_7B_AVX512F (1U << 16)
#define CPUID_7B_AVX512DQ (1U << 17)
#define CPUID_7B_RDSEED (1U << 18)
#define CPUID_7B_ADX (1U << 19)
#define CPUID_7B_SMAP (1U << 20)
#define CPUID_7B_AVX512IFMA (1U << 21)
#define CPUID_7B_CLFLUSHOPT (1U << 23)
#define CPUID_7B_CLWB (1U << 24)
#define CPUID_7B_AVX512CD (1U << 28)
#define CPUID_7B_SHA (1U << 29)
#define CPUID_7B_AVX512BW (1U << 30)
#define CPUID_7B_AVX512VL (1U << 31)

#define CPUID_7C_AVX512VBMI (1U << 1)
#define CPUID_7C_UMIP (1U << 2)
#define CPUID_7C_PKU (1U << 3)
#define CPUID_7C_OSPKE (1U << 4)
#define CPUID_7C_WAITPKG (1U << 5)
#define CPUID_7C_AVX512VBMI2 (1U << 6)
#define CPUID_7C_SHSTK (1U << 7)
#define CPUID_7C_GFNI (1U << 8)
#define CPUID_7C_VAES (1U << 9)
#define CPUID_7C_VPCLMULQDQ (1U << 10))
#define CPUID_7C_AVX512VNNI (1U << 11)
#define CPUID_7C_AVX512BITALG (1U << 12)
#define CPUID_7C_TME_EN (1U << 13)
#define CPUID_7C_AVX512VPOPCNTDQ (1U << 14)
#define CPUID_7C_RDPID (1U << 22)
#define CPUID_7C_KL (1U << 23)
#define CPUID_7C_CLDEMOTE (1U << 25)
#define CPUID_7C_MOVDIRI (1U << 27)
#define CPUID_7C_MOVDIR64B (1U << 28)
#define CPUID_7C_ENQCMD (1U << 29)

#define CPUID_7D_UINTR (1U << 5)
#define CPUID_7D_AVX512VP2INTERSECT (1U << 8)
#define CPUID_7D_SERIALIZE (1U << 14)
#define CPUID_7D_TSXLDTRK (1U << 16)
#define CPUID_7D_PCONFIG (1U << 18)
#define CPUID_7D_IBT (1U << 20)
#define CPUID_7D_AMX_BF16 (1U << 22)
#define CPUID_7D_AVX512FP16 (1U << 23)
#define CPUID_7D_AMX_TILE (1U << 24)
#define CPUID_7D_AMX_INT8 (1U << 25)

#define RFLAGS_CF (1ULL << 0)
#define RFLAGS_BRKI (1ULL << 1)
#define RFLAGS_PF (1ULL << 2)
#define RFLAGS_AF (1ULL << 4)
#define RFLAGS_ZF (1ULL << 6)
#define RFLAGS_SF (1ULL << 7)
#define RFLAGS_TF (1ULL << 8)
#define RFLAGS_IF (1ULL << 9)
#define RFLAGS_DF (1ULL << 10)
#define RFLAGS_OF (1ULL << 11)
#define RFLAGS_IOPL (3uLL << 12)
#define RFLAGS_NT (1ULL << 14)
#define RFLAGS_RF (1ULL << 16)
#define RFLAGS_VM (1ULL << 17)
#define RFLAGS_AC (1ULL << 18)
#define RFLAGS_VIF (1ULL << 19)
#define RFLAGS_VIP (1ULL << 20)
#define RFLAGS_ID (1ULL << 21)

#define RFLAGS_USER_MASK                                                     \
	(RFLAGS_CF | RFLAGS_PF | RFLAGS_AF | RFLAGS_ZF | RFLAGS_SF | RFLAGS_DF | \
	 RFLAGS_OF | RFLAGS_AC | RFLAGS_ID)

#define XCR0_X87 (1ULL << 0)
#define XCR0_SSE (1ULL << 1)
#define XCR0_AVX (1ULL << 2)
#define XCR0_AXV512_OPMASK (1ULL << 5)
#define XCR0_AVX512_ZMM_HI256 (1ULL << 6)
#define XCR0_AVX512_HI16_ZMM (1ULL << 7)

#define CR0_PE (1ULL << 0)
#define CR0_MP (1ULL << 1)
#define CR0_EM (1ULL << 2)
#define CR0_TS (1ULL << 3)
#define CR0_ET (1ULL << 4)
#define CR0_NE (1ULL << 5)
#define CR0_WP (1ULL << 16)
#define CR0_AM (1ULL << 18)
#define CR0_NW (1ULL << 29)
#define CR0_CD (1ULL << 30)
#define CR0_PG (1ULL << 31)

#define CR4_VME (1ULL << 0)
#define CR4_PVI (1ULL << 1)
#define CR4_TSD (1ULL << 2)
#define CR4_DE (1ULL << 3)
#define CR4_PSE (1ULL << 4)
#define CR4_PAE (1ULL << 5)
#define CR4_MCE (1ULL << 6)
#define CR4_PGE (1ULL << 7)
#define CR4_PCE (1ULL << 8)
#define CR4_OSFXSR (1ULL << 9)
#define CR4_OSXMMEXCPT (1ULL << 10)
#define CR4_UMIP (1ULL << 11)
#define CR4_LA57 (1ULL << 12)
#define CR4_VMXE (1ULL << 13)
#define CR4_SMXE (1ULL << 14)
#define CR4_FSGSBASE (1ULL << 16)
#define CR4_PCIDE (1ULL << 17)
#define CR4_OSXSAVE (1ULL << 18)
#define CR4_SMEP (1ULL << 20)
#define CR4_SMAP (1ULL << 21)
#define CR4_PKE (1ULL << 22)
#define CR4_CET (1ULL << 23)
#define CR4_PKS (1ULL << 24)

#define MSR_EFER_SCE (1ULL << 0)
#define MSR_EFER_LME (1ULL << 8)
#define MSR_EFER_LMA (1ULL << 10)
#define MSR_EFER_NXE (1ULL << 11)
#define MSR_EFER_SVME (1ULL << 12)
#define MSR_EFER_LMSLE (1ULL << 13)
#define MSR_EFER_FFXSR (1ULL << 14)
#define MSR_EFER_TCE (1ULL << 15)

#define MSR_PAT 0x277
#define MSR_EFER 0xC0000080
#define MSR_STAR 0xC0000081
#define MSR_LSTAR 0xC0000082
#define MSR_CSTAR 0xC0000083
#define MSR_SFMASK 0xC0000084
#define MSR_FS_BASE 0xC0000100
#define MSR_GS_BASE 0xC0000101
#define MSR_KERNEL_GS_BASE 0xC0000102

#define PAT_UC 0x0
#define PAT_WC 0x1
#define PAT_WT 0x4
#define PAT_WP 0x5
#define PAT_WB 0x6
#define PAT_UCM 0x7

#define CPL_USER 0x3
#define CPL_KERNEL 0x0

#define FPU_FCW_OFFSET 0
#define FPU_MXCSR_OFFSET 24
#define FPU_DEFAULT_FCW 0x37F
#define FPU_DEFAULT_MXCSR 0x1F80

static inline uint64_t rdmsr(uint32_t msr) {
	uint32_t edx, eax;
	asm volatile("rdmsr" : "=a"(eax), "=d"(edx) : "c"(msr) : "memory");
	return ((uint64_t)edx << 32) | eax;
}

static inline void wrmsr(uint32_t msr, uint64_t value) {
	uint32_t edx = value >> 32;
	uint32_t eax = (uint32_t)value;
	asm volatile("wrmsr" ::"a"(eax), "c"(msr), "d"(edx) : "memory");
}

#define write_cr(reg, val) \
	asm volatile("mov cr" reg ", %0" ::"r"(val) : "memory");

#define read_cr(reg)                                         \
	({                                                       \
		size_t cr;                                           \
		asm volatile("mov %0, cr" reg : "=r"(cr)::"memory"); \
		cr;                                                  \
	})

static inline bool cpuid(uint32_t leaf, uint32_t subleaf, uint32_t *eax,
						 uint32_t *ebx, uint32_t *ecx, uint32_t *edx) {
	uint32_t cpuid_max;
	asm volatile("cpuid"
				 : "=a"(cpuid_max)
				 : "a"(leaf & 0x80000000)
				 : "ebx", "ecx", "edx");
	if (leaf > cpuid_max)
		return false;
	asm volatile("cpuid"
				 : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
				 : "a"(leaf), "c"(subleaf));
	return true;
}

static inline void xsave(void *ctx) {
	asm volatile("xsave [%0]" ::"r"(ctx), "a"(0xFFFFFFFF), "d"(0xFFFFFFFF)
				 : "memory");
}

static inline void xrstor(void *ctx) {
	asm volatile("xrstor [%0]" ::"r"(ctx), "a"(0xFFFFFFFF), "d"(0xFFFFFFFF)
				 : "memory");
}

static inline void fxsave(void *ctx) {
	asm volatile("fxsave [%0]" ::"r"(ctx) : "memory");
}

static inline void fxrstor(const void *ctx) {
	asm volatile("fxrstor [%0]" ::"r"(ctx) : "memory");
}

static inline void wrxcr(uint32_t reg, uint64_t val) {
	uint32_t eax = val;
	uint32_t edx = val >> 32;
	asm volatile("xsetbv" ::"a"(eax), "d"(edx), "c"(reg) : "memory");
}

static inline uint64_t rdxcr(uint32_t reg) {
	uint32_t eax, edx;
	asm volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(reg));
	return ((uint64_t)edx << 32) | eax;
}

#endif

// socrates OS3.0.304.0.WMKCNXM UFSDxe only. This is a sparse patch,
// not a standalone EFI driver. Only copy the ranges in xiaomi-socrates.json.
// File offsets equal RVAs for .text. All new references are PC-relative.
.text
image:
.org 0x369c
    mov w0, #0                    // keep the existing ExitBootServices patch
    ret
.org 0x38f0
    bl init_lock
.org 0x3a00
    mov w0, wzr                   // keep the ABL domain on the UFS boot path
.org 0x3a0c
    bl open_device
.org 0x3a50
    bl device_info
.org 0x9574
    bl start_device               // 0xd0 only, keep the CBNZ at 0x9578
.org 0xfc34
    bl power
.org 0xff54
    b warm
.org 0xff80
    bl peer_get

// Zero padding at the end of the executable section, before .data.
.org 0x1bee0
status_guid:                       // EFI_STATUS_CODE_RUNTIME_PROTOCOL_GUID
    .word 0xd2b2b828
    .hword 0x0826, 0x48a7
    .byte 0xb3, 0xdf, 0x98, 0x3c, 0x00, 0x60, 0x24, 0xf0
start_device:
    mov w1, #1
    b start_unit

.org 0x1bf00
warm:
    bl clocks                     // original call with original arguments
    ldrb w8, [x19, #1]
    cbnz w8, image + 0xff58       // do not wake an already initialized host
    mov x0, x19
    mov w1, wzr
    bl exit_hibern8
    mov x0, x19
    bl image + 0xe204             // drain stale UIC errors before PEER_GET
    b image + 0xff58              // keep the original peer and queue checks

// Each replaced call takes at most two integer arguments. Tail-call the
// original callee with its return address intact, even without a router.
.macro checkpoint name, step, target
\name:
    adr x16, image + \target
    mov w17, #(0x8550 + \step)
    b report
.endm
checkpoint init_lock,   1, 0x71d0
checkpoint open_device, 2, 0x94ec
checkpoint power,       3, 0x174f8
checkpoint clocks,      4, 0x16904
checkpoint exit_hibern8,5, 0xeda8
checkpoint peer_get,    6, 0xfabc
checkpoint start_unit,  7, 0xaa0c
checkpoint device_info, 8, 0x96a8

report:
    stp x0, x1, [sp, #-48]!
    stp x16, x30, [sp, #16]
    str w17, [sp, #32]
    adr x8, image + 0x1e078       // UFSDxe gBS
    ldr x8, [x8]
    cbz x8, resume
    ldr x8, [x8, #0x140]         // LocateProtocol
    adr x0, status_guid
    mov x1, xzr
    add x2, sp, #40
    blr x8
    cbnz x0, resume
    ldr x8, [sp, #40]
    cbz x8, resume
    ldr x8, [x8]                 // ReportStatusCode
    mov w0, #1                   // EFI_PROGRESS_CODE
    ldr w1, [sp, #32]
    movk w1, #0x0305, lsl #16    // EFI_SOFTWARE_DXE_BS_DRIVER | OEM operation
    mov w2, #1
    mov x3, xzr
    mov x4, xzr
    blr x8
resume:
    ldp x16, x30, [sp, #16]
    ldp x0, x1, [sp], #48
    br x16
.org 0x1c000                     // assembler rejects overflow into .data

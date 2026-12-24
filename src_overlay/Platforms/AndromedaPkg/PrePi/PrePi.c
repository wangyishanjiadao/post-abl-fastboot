/** @file

  Copyright (c) 2011-2017, ARM Limited. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <PiPei.h>

#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugAgentLib.h>
#include <Library/PrePiLib.h>
#include <Library/PrintLib.h>
#include <Library/PrePiHobListPointerLib.h>
#include <Library/TimerLib.h>
#include <Library/PerformanceLib.h>

#include <Ppi/GuidedSectionExtraction.h>
#include <Ppi/ArmMpCoreInfo.h>
#include <Ppi/SecPerformance.h>

#include "PrePi.h"

#include <Library/MemoryMapHelperLib.h>
#include <Library/PablHwWdog.h>
#if defined(USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
#include <Library/FrameBufferSerialPortLib.h>
#endif

////////////////////////////////////////////
// Patch: call lk scheduler related function.
#include <Library/ConfigurationMapHelperLib.h>
#include <Library/SecProtocolFinderLib.h>
////////////////////////////////////////////
#include <Guid/DxeMemoryProtectionSettings.h>
#include <Guid/MmMemoryProtectionSettings.h>

#define IS_XIP()  (((UINT64)FixedPcdGet64 (PcdFdBaseAddress) > mSystemMemoryEnd) ||\
                  ((FixedPcdGet64 (PcdFdBaseAddress) + FixedPcdGet32 (PcdFdSize)) <= FixedPcdGet64 (PcdSystemMemoryBase)))

UINT64  mSystemMemoryEnd = FixedPcdGet64 (PcdSystemMemoryBase) +
                           FixedPcdGet64 (PcdSystemMemorySize) - 1;

#if FixedPcdGetBool (PcdPablPrePiDiagnostics)
extern VOID PrePiDiagnosticVectors (VOID);
STATIC UINTN mPreviousVbar;

// Literal writes work before HOB creation and do not depend on DEBUG_INFO.
#define PREPI_MARK(Text)  SerialPortWrite ((UINT8 *)(Text "\r\n"), sizeof (Text "\r\n") - 1)

VOID
PrePiReportFault (
  UINTN Slot, UINTN El, UINT64 Esr, UINT64 Elr, UINT64 Far, UINT64 Lr
  )
{
  CHAR8 Buffer[160];
  UINTN Length;

  // Avoid recursive reporting if the framebuffer itself is inaccessible.
  ArmWriteVBar (mPreviousVbar);
  ArmInstructionSynchronizationBarrier ();
  PREPI_MARK ("[FAULT] PrePi");
  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "EL%u slot=%u ESR=%016lx\r\nELR=%016lx FAR=%016lx\r\nLR=%016lx\r\n",
             (UINT32)El, (UINT32)Slot, Esr, Elr, Far, Lr
             );
  SerialPortWrite ((UINT8 *)Buffer, Length);
  CpuDeadLoop ();
}
#else
#define PREPI_MARK(Text)  do { } while (0)
#endif

////////////////////////////////////////////
// Patch: call lk scheduler related function.
extern VOID _ModuleEntryPoint(VOID);
VOID PeiContinueBoot(VOID* ARGS);
VOID* PeiServiceTablePtr = NULL;
////////////////////////////////////////////
EFI_STATUS
GetPlatformPpi (
  IN  EFI_GUID  *PpiGuid,
  OUT VOID      **Ppi
  )
{
  UINTN                   PpiListSize;
  UINTN                   PpiListCount;
  EFI_PEI_PPI_DESCRIPTOR  *PpiList;
  UINTN                   Index;

  PpiListSize = 0;
  ArmPlatformGetPlatformPpiList (&PpiListSize, &PpiList);
  PpiListCount = PpiListSize / sizeof (EFI_PEI_PPI_DESCRIPTOR);
  for (Index = 0; Index < PpiListCount; Index++, PpiList++) {
    if (CompareGuid (PpiList->Guid, PpiGuid) == TRUE) {
      *Ppi = PpiList->Ppi;
      return EFI_SUCCESS;
    }
  }

  return EFI_NOT_FOUND;
}

VOID
PrePiMain (
  IN  UINT64  StartTimeStamp,
  IN  UINT64  AblFdtAddr
  )
{
  EFI_HOB_HANDOFF_INFO_TABLE  *HobList;
  ARM_MP_CORE_INFO_PPI        *ArmMpCoreInfoPpi;
  UINTN                       ArmCoreCount;
  ARM_CORE_INFO               *ArmCoreInfoTable;
  EFI_STATUS                  Status;
  CHAR8                       Buffer[100];
  UINTN                       CharCount;
  UINTN                       StacksSize;
  FIRMWARE_SEC_PERFORMANCE    Performance;
/////////////////////////////////////////////
// Patch: call lk scheduler related function.
  STATIC BOOLEAN              SchedulerBooted      = FALSE;
  UINT32                      EnableMultiThreading = 0;
/////////////////////////////////////////////

  DXE_MEMORY_PROTECTION_SETTINGS DxeSettings;
  MM_MEMORY_PROTECTION_SETTINGS  MmSettings;

  UINTN MemoryBase     = 0;
  UINTN MemorySize     = 0;
  UINTN UefiMemoryBase = 0;
  UINTN UefiMemorySize = 0;
  UINTN StacksBase     = 0;

  ARM_MEMORY_REGION_DESCRIPTOR_EX DxeHeap;
  ARM_MEMORY_REGION_DESCRIPTOR_EX UefiStack;
  ARM_MEMORY_REGION_DESCRIPTOR_EX UefiFd;

  Status = LocateMemoryMapAreaByName("DXE Heap", &DxeHeap);
  ASSERT_EFI_ERROR (Status);

  Status = LocateMemoryMapAreaByName("UEFI Stack", &UefiStack);
  ASSERT_EFI_ERROR (Status);

  Status = LocateMemoryMapAreaByName("UEFI FD", &UefiFd);
  ASSERT_EFI_ERROR (Status);

  // Declare UEFI region
  MemoryBase     = FixedPcdGet32(PcdSystemMemoryBase);
  MemorySize     = FixedPcdGet32(PcdSystemMemorySize);
  UefiMemoryBase = DxeHeap.Address;
  UefiMemorySize = DxeHeap.Length;
  StacksBase     = UefiStack.Address;
  StacksSize     = UefiStack.Length;
  StacksBase     = UefiMemoryBase + UefiMemorySize - StacksSize;

  // If ensure the FD is either part of the System Memory or totally outside of the System Memory (XIP)
  ASSERT (
    IS_XIP () ||
    ((UefiFd.Address >= MemoryBase) &&
     ((UINT64)(UefiFd.Address + UefiFd.Length) <= (UINT64)mSystemMemoryEnd))
    );

  // Initialize the architecture specific bits
  ArchInitialize ();

  // Initialize the Serial Port
  SerialPortInitialize ();
#if defined(USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
  if (!FixedPcdGetBool (PcdPablEarlyVerboseScreenLog)) {
    FbConInitSilentBoot ();
  }
#endif
#if FixedPcdGetBool (PcdPablPrePiDiagnostics)
  PREPI_MARK ("[DIAG-10] PrePi");
  mPreviousVbar = ArmReadVBar ();
  ArmWriteVBar ((UINTN)PrePiDiagnosticVectors);
  ArmInstructionSynchronizationBarrier ();
#endif
  CharCount = AsciiSPrint (
                Buffer,
                sizeof (Buffer),
                "UEFI firmware (version %s built at %a on %a)\n\r",
                (CHAR16 *)PcdGetPtr (PcdFirmwareVersionString),
                __TIME__,
                __DATE__
                );

  SerialPortWrite ((UINT8 *)Buffer, CharCount);

  CharCount = AsciiSPrint (
                Buffer,
                sizeof (Buffer),
                "PrePi: ABL FDT handoff x0=0x%016lx\n\r",
                AblFdtAddr
                );
  SerialPortWrite ((UINT8 *)Buffer, CharCount);

  if (FixedPcdGetBool (PcdBootHwWdogGuard)) {
    UINT32 WdogMs = FixedPcdGet32 (PcdBootHwWdogTimeoutMs);
    UINT64 SetRet = 0;
    UINT64 EnRet  = 0;

    PablGhWdogArm (WdogMs, &SetRet, &EnRet);
    CharCount = AsciiSPrint (
                  Buffer,
                  sizeof (Buffer),
                  "PrePi: HW WDOG guard armed (%u ms, set=0x%x en=0x%x)\n\r",
                  WdogMs,
                  (UINT32)SetRet,
                  (UINT32)EnRet
                  );
    SerialPortWrite ((UINT8 *)Buffer, CharCount);
  }


  // Initialize the Debug Agent for Source Level Debugging
  PREPI_MARK ("[P01] Debug agent");
  InitializeDebugAgent (DEBUG_AGENT_INIT_POSTMEM_SEC, NULL, NULL);
  SaveAndSetDebugTimerInterrupt (TRUE);

  // Declare the PI/UEFI memory region
  PREPI_MARK ("[P02] Construct HOB");
#if FixedPcdGetBool (PcdPablPrePiDiagnostics)
  // This is unused DXE heap at this point. Drop inherited cache lines before
  // writing the initial HOBs with the MMU off, never after creating the list.
  InvalidateDataCacheRange ((VOID *)UefiMemoryBase, MIN (UefiMemorySize, SIZE_64KB));
  ArmDataSynchronizationBarrier ();
#endif
  HobList = HobConstructor (
              (VOID *)UefiMemoryBase,
              UefiMemorySize,
              (VOID *)UefiMemoryBase,
              (VOID *)StacksBase // The top of the UEFI Memory is reserved for the stacks
              );
  PREPI_MARK ("[P03] Set HOB pointer");
  PrePeiSetHobList (HobList);
#if FixedPcdGetBool (PcdPablPrePiDiagnostics)
  if ((PrePeiGetHobList () != HobList) ||
      (HobList->EfiMemoryBottom != UefiMemoryBase) ||
      (HobList->EfiMemoryTop != UefiMemoryBase + UefiMemorySize)) {
    PREPI_MARK ("[FAIL] HOB readback");
    CpuDeadLoop ();
  }
#endif

  // Initialize MMU and Memory HOBs (Resource Descriptor HOBs)
  PREPI_MARK ("[P04] HOB OK, debug print");
  if (FixedPcdGetBool (PcdPablEarlyVerboseScreenLog)) {
    DEBUG ((EFI_D_INFO, "PrePi: enter MemoryPeim (base=0x%lx size=0x%lx)\n", (UINT64)UefiMemoryBase, (UINT64)UefiMemorySize));
  }
  PREPI_MARK ("[P05] Enter MemoryPeim");
  Status = MemoryPeim (UefiMemoryBase, UefiMemorySize);
#if FixedPcdGetBool (PcdPablPrePiDiagnostics)
  if (EFI_ERROR (Status) || !ArmMmuEnabled ()) {
    PREPI_MARK ("[FAIL] MemoryPeim or MMU off");
    CpuDeadLoop ();
  }
#endif
  PREPI_MARK ("[P06] MMU on");
  ASSERT_EFI_ERROR (Status);
  if (FixedPcdGetBool (PcdPablEarlyVerboseScreenLog)) {
    DEBUG ((EFI_D_INFO, "PrePi: MemoryPeim OK\n"));
  }

  BuildGuidDataHob (&gPablAblFdtHobGuid, &AblFdtAddr, sizeof (AblFdtAddr));

  BuildStackHob (StacksBase, StacksSize);

  // TODO: Call CpuPei as a library
  BuildCpuHob (ArmGetPhysicalAddressBits (), PcdGet8 (PcdPrePiCpuIoSize));

  if (ArmIsMpCore ()) {
    // Only MP Core platform need to produce gArmMpCoreInfoPpiGuid
    Status = GetPlatformPpi (&gArmMpCoreInfoPpiGuid, (VOID **)&ArmMpCoreInfoPpi);

    // On MP Core Platform we must implement the ARM MP Core Info PPI (gArmMpCoreInfoPpiGuid)
    ASSERT_EFI_ERROR (Status);

    // Build the MP Core Info Table
    ArmCoreCount = 0;
    Status       = ArmMpCoreInfoPpi->GetMpCoreInfo (&ArmCoreCount, &ArmCoreInfoTable);
    if (!EFI_ERROR (Status) && (ArmCoreCount > 0)) {
      // Build MPCore Info HOB
      BuildGuidDataHob (&gArmMpCoreInfoGuid, ArmCoreInfoTable, sizeof (ARM_CORE_INFO) * ArmCoreCount);
    }
  }

  // Store timer value logged at the beginning of firmware image execution
  Performance.ResetEnd = GetTimeInNanoSecond (StartTimeStamp);

  // Build SEC Performance Data Hob
  BuildGuidDataHob (&gEfiFirmwarePerformanceGuid, &Performance, sizeof (Performance));

  // Set the Boot Mode
  SetBootMode (ArmPlatformGetBootMode ());

  // Initialize Platform HOBs (CpuHob and FvHob)
  if (FixedPcdGetBool (PcdPablEarlyVerboseScreenLog)) {
    DEBUG ((EFI_D_INFO, "PrePi: enter PlatformPeim\n"));
  }
  PREPI_MARK ("[P07] Enter PlatformPeim");
  Status = PlatformPeim ();
#if FixedPcdGetBool (PcdPablPrePiDiagnostics)
  if (EFI_ERROR (Status)) {
    CharCount = AsciiSPrint (Buffer, sizeof (Buffer), "[FAIL] PlatformPeim %r\r\n", Status);
    SerialPortWrite ((UINT8 *)Buffer, CharCount);
    CpuDeadLoop ();
  }
#endif
  ASSERT_EFI_ERROR (Status);
  if (FixedPcdGetBool (PcdPablEarlyVerboseScreenLog)) {
    DEBUG ((EFI_D_INFO, "PrePi: PlatformPeim OK\n"));
  }

  PREPI_MARK ("[P08] PlatformPeim returned");
  DxeSettings =
      (DXE_MEMORY_PROTECTION_SETTINGS)DXE_MEMORY_PROTECTION_SETTINGS_OFF;
  MmSettings =
      (MM_MEMORY_PROTECTION_SETTINGS)MM_MEMORY_PROTECTION_SETTINGS_OFF;

  BuildGuidDataHob(
      &gDxeMemoryProtectionSettingsGuid, &DxeSettings, sizeof(DxeSettings));

  BuildGuidDataHob(
      &gMmMemoryProtectionSettingsGuid, &MmSettings, sizeof(MmSettings));

  // Now, the HOB List has been initialized, we can register performance information
  PERF_START (NULL, "PEI", NULL, StartTimeStamp);

  // SEC phase needs to run library constructors by hand.
  PREPI_MARK ("[P09] Constructors");
  ProcessLibraryConstructorList ();
/////////////////////////////////////////////
// Patch: call lk scheduler related function.
//
  // Try start scheduler
  Status = LocateConfigurationMapUINT32ByName("EnableMultiThreading", &EnableMultiThreading);
  if (!EFI_ERROR(Status) && EnableMultiThreading && !SchedulerBooted){
    // Start up scheduler
    SchedulerBooted = TRUE;
    // Backup Service Table
    PeiServiceTablePtr = (VOID *)ArmReadTpidrurw();
    PREPI_MARK ("[P10] Start scheduler");
    StartUpScheduler(PeiContinueBoot, &_ModuleEntryPoint);
  }

  PeiContinueBoot(NULL);
}

VOID
PeiContinueBoot(VOID* ARGS)
{
  EFI_STATUS Status;

  // Restore Service Table if needed
  if (PeiServiceTablePtr != NULL)
    ArmWriteTpidrurw((UINTN)PeiServiceTablePtr);
//
/////////////////////////////////////////////
  // Assume the FV that contains the SEC (our code) also contains a compressed FV.
  PREPI_MARK ("[P11] Decompress FV");
  Status = DecompressFirstFv ();
  ASSERT_EFI_ERROR (Status);

  // Load the DXE Core and transfer control to it
  PREPI_MARK ("[P12] Load DXE Core");
#if FixedPcdGetBool (PcdPablPrePiDiagnostics)
  ArmWriteVBar (mPreviousVbar);
  ArmInstructionSynchronizationBarrier ();
#endif
  Status = LoadDxeCoreFromFv (NULL, 0);
  ASSERT_EFI_ERROR (Status);
}

VOID
CEntryPoint (
  IN UINTN   MpId,
  IN UINT64  AblFdtAddr
  )
{
  UINT64  StartTimeStamp;
  EFI_STATUS Status;
  ARM_MEMORY_REGION_DESCRIPTOR_EX UefiFd;

  // Initialize the platform specific controllers
  ArmPlatformInitialize (0);

  if (PerformanceMeasurementEnabled ()) {
    // Initialize the Timer Library to setup the Timer HW controller
    TimerConstructor ();
    // We cannot call yet the PerformanceLib because the HOB List has not been initialized
    StartTimeStamp = GetPerformanceCounter ();
  } else {
    StartTimeStamp = 0;
  }

  // Data Cache enabled on Primary core when MMU is enabled.
  ArmDisableDataCache ();
  // Invalidate instruction cache
  ArmInvalidateInstructionCache ();
  // Enable Instruction Caches on all cores.
  ArmEnableInstructionCache ();

  // Define the Global Variable region when we are not running in XIP
  if (!IS_XIP ()) {
    if (ArmIsMpCore ()) {
      // Signal the Global Variable Region is defined (event: ARM_CPU_EVENT_DEFAULT)
      ArmCallSEV ();
    }
  }

  Status = LocateMemoryMapAreaByName("UEFI FD", &UefiFd);
  ASSERT_EFI_ERROR (Status);

  InvalidateDataCacheRange (
    (VOID *)UefiFd.Address,
    UefiFd.Length
    );

  // Goto primary Main.
  PrePiMain (StartTimeStamp, AblFdtAddr);

  // DXE Core should always load and never return
  ASSERT (FALSE);
}
////////////////////////////////////////////
// Patch: call lk scheduler related function.
VOID
SecondaryCoreCEntry (
  IN UINTN CpuIdx
  )
{
  // Jump to the secondary entry we found in XBL Sec
  BootSecondaryCpu (CpuIdx);
}
////////////////////////////////////////////

/** @file

  Copyright (c) 2011-2014, ARM Limited. All rights reserved.
  Copyright (c) 2014, Linaro Limited. All rights reserved.
  Copyright (c) 2023, DuoWoA Authors. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent


  NOTICE:
    Some Addresses, Protocols, Functions and Guids are got from decompile tools.

**/

#include <PiPei.h>

#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/SecProtocolFinderLib.h>
#include "PlatformPeiLibInternal.h"

STATIC
EFI_STATUS
CfgGetMemInfoByName(
    CHAR8 *RegionName, ARM_MEMORY_REGION_DESCRIPTOR_EX *MemRegions)
{
  return LocateMemoryMapAreaByName(RegionName, MemRegions);
}

STATIC
EFI_STATUS
CfgGetMemInfoByAddress(
    UINT64 RegionBaseAddress, ARM_MEMORY_REGION_DESCRIPTOR_EX *MemRegions)
{
  return LocateMemoryMapAreaByAddress(RegionBaseAddress, MemRegions);
}

STATIC
EFI_STATUS
CfgGetCfgInfoString(CHAR8 *Key, CHAR8 *Value, UINTN *ValBuffSize)
{
  if (AsciiStriCmp(Key, "OsTypeString") == 0) {
    AsciiStrCpyS(Value, *ValBuffSize, "WP");
    return EFI_SUCCESS;
  }

  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
CfgGetCfgInfoVal(CHAR8 *Key, UINT32 *Value)
{
  return LocateConfigurationMapUINT32ByName(Key, Value);
}

STATIC
EFI_STATUS
CfgGetCfgInfoVal64(CHAR8 *Key, UINT64 *Value)
{
  return LocateConfigurationMapUINT64ByName(Key, Value);
}

STATIC
UINTN
SFlush(VOID) { return EFI_SUCCESS; }

STATIC
UINTN
SControl(IN UINTN Arg, IN UINTN Param) { return EFI_SUCCESS; }

STATIC
BOOLEAN
SPoll(VOID) { return TRUE; }

STATIC
UINTN
SDrain(VOID) { return EFI_SUCCESS; }

STATIC
EFI_STATUS
ShInstallLib(IN CHAR8 *LibName, IN UINT32 LibVersion, IN VOID *LibIntf)
{
  return EFI_SUCCESS;
}

UefiCfgLibType ConfigLib = {0x00010002,          CfgGetMemInfoByName,
                            CfgGetCfgInfoString, CfgGetCfgInfoVal,
                            CfgGetCfgInfoVal64,  CfgGetMemInfoByAddress};

SioPortLibType SioLib = {
    0x00010001, SerialPortRead, SerialPortWrite, SPoll,
    SDrain,     SFlush,         SControl,        SerialPortSetAttributes,
};

STATIC
EFI_STATUS
ShLoadLib(CHAR8 *LibName, UINT32 LibVersion, VOID **LibIntf)
{
  if (LibIntf == NULL)
    return EFI_NOT_FOUND;

  if (AsciiStriCmp(LibName, "UEFI Config Lib") == 0) {
    *LibIntf = &ConfigLib;
    return EFI_SUCCESS;
  }

  if (AsciiStriCmp(LibName, "SerialPort Lib") == 0) {
    *LibIntf = &SioLib;
    return EFI_SUCCESS;
  }

  return EFI_NOT_FOUND;
}

ShLibLoaderType ShLib = {0x00010001, ShInstallLib, ShLoadLib};

#if FixedPcdGetBool (PcdPablPrePiDiagnostics)
#define TRACE_HOB(Text) SerialPortWrite ((UINT8 *)(Text "\r\n"), sizeof (Text "\r\n") - 1)
#else
#define TRACE_HOB(Text) do { } while (0)
#endif

// GetNextHob advances by HobLength without checking for zero. Validate the
// original chain against the DXE heap before appending any FV2 allocations.
STATIC
EFI_STATUS
BuildMemHobForFv (VOID)
{
  ARM_MEMORY_REGION_DESCRIPTOR_EX Heap;
  EFI_HOB_HANDOFF_INFO_TABLE       *Hit;
  EFI_HOB_GENERIC_HEADER           *Header;
  EFI_HOB_FIRMWARE_VOLUME2         *Fv;
  UINTN                            Cursor, End, Top, Length, FvCount;

  Hit = GetHobList ();
  if (EFI_ERROR (LocateMemoryMapAreaByName ("DXE Heap", &Heap)) ||
      Hit == NULL || (UINTN)Hit != Heap.Address ||
      Heap.Length < sizeof (*Hit) + sizeof (*Header) ||
      Heap.Length > MAX_UINTN - Heap.Address) {
    DEBUG ((DEBUG_ERROR, "[HOB] invalid base %p\n", Hit));
    return EFI_COMPROMISED_DATA;
  }

  End = Hit->EfiEndOfHobList;
  Top = Heap.Address + Heap.Length;
  DEBUG ((DEBUG_INFO, "[HOB] base=%p end=0x%lx\n", Hit, (UINT64)End));
  if (Hit->Header.HobType != EFI_HOB_TYPE_HANDOFF ||
      Hit->Header.HobLength != sizeof (*Hit) ||
      End < Heap.Address + sizeof (*Hit) || End > Top - sizeof (*Header) ||
      (End & 7) != 0 || Hit->EfiFreeMemoryBottom != End + sizeof (*Header) ||
      Hit->EfiFreeMemoryTop < Hit->EfiFreeMemoryBottom || Hit->EfiFreeMemoryTop > Top) {
    DEBUG ((DEBUG_ERROR, "[HOB] invalid handoff or bounds\n"));
    return EFI_COMPROMISED_DATA;
  }

  FvCount = 0;
  for (Cursor = (UINTN)Hit + sizeof (*Hit); Cursor < End; Cursor += Length) {
    Header = (EFI_HOB_GENERIC_HEADER *)Cursor;
    Length = Header->HobLength;
    if (Length < sizeof (*Header) || (Length & 7) != 0 || Length > End - Cursor ||
        Header->HobType == EFI_HOB_TYPE_END_OF_HOB_LIST ||
        (Header->HobType == EFI_HOB_TYPE_FV2 && Length < sizeof (*Fv))) {
      DEBUG ((DEBUG_ERROR, "[HOB] bad record at %p type=%x len=%x\n",
              Header, Header->HobType, (UINT32)Length));
      return EFI_COMPROMISED_DATA;
    }
    if (Header->HobType == EFI_HOB_TYPE_FV2) {
      FvCount++;
    }
  }

  Header = (EFI_HOB_GENERIC_HEADER *)End;
  if (Header->HobType != EFI_HOB_TYPE_END_OF_HOB_LIST || Header->HobLength != sizeof (*Header)) {
    DEBUG ((DEBUG_ERROR, "[HOB] invalid terminator at %p\n", Header));
    return EFI_COMPROMISED_DATA;
  }
  if (FvCount == 0) {
    return EFI_SUCCESS;
  }
  if (FvCount > (Hit->EfiFreeMemoryTop - Hit->EfiFreeMemoryBottom) / sizeof (EFI_HOB_MEMORY_ALLOCATION)) {
    return EFI_OUT_OF_RESOURCES;
  }
  // Stop at the saved end even though BuildMemoryAllocationHob extends the list.
  for (Cursor = (UINTN)Hit + sizeof (*Hit); Cursor < End; Cursor += Length) {
    Header = (EFI_HOB_GENERIC_HEADER *)Cursor;
    Length = Header->HobLength;
    if (Length < sizeof (*Header) || (Length & 7) != 0 || Length > End - Cursor) {
      return EFI_COMPROMISED_DATA;
    }
    if (Header->HobType == EFI_HOB_TYPE_FV2) {
      Fv = (EFI_HOB_FIRMWARE_VOLUME2 *)Header;
      if (Length < sizeof (*Fv) || Fv->Length == 0 ||
          Fv->Length > MAX_UINTN - EFI_PAGE_MASK ||
          Fv->BaseAddress > MAX_UINTN - EFI_PAGES_TO_SIZE (EFI_SIZE_TO_PAGES (Fv->Length))) {
        return EFI_COMPROMISED_DATA;
      }
      BuildMemoryAllocationHob (Fv->BaseAddress, EFI_PAGES_TO_SIZE (EFI_SIZE_TO_PAGES (Fv->Length)),
                                EfiBootServicesData);
    }
  }
  return EFI_SUCCESS;
}

STATIC GUID gEfiInfoBlkHobGuid   = EFI_INFORMATION_BLOCK_GUID;
STATIC GUID gFvDecompressHobGuid = EFI_FV_DECOMPRESS_GUID;
STATIC GUID gEfiShLibHobGuid     = EFI_SHIM_LIBRARY_GUID;

STATIC EFI_STATUS InstallPlatformHob (VOID)
{
  static int initialized = 0;

  if (!initialized) {
    ARM_MEMORY_REGION_DESCRIPTOR_EX InfoBlk;
    EFI_STATUS Status = LocateMemoryMapAreaByName("Info Blk", &InfoBlk);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    UINTN Data3 = (UINTN)PcdGet64 (PcdFvBaseAddress);
    UINTN InfoBlkAddress = InfoBlk.Address;
    UINTN ShLibAddress   = (UINTN)&ShLib;
    UINTN SchedIntf=0;
    UINTN DTBExtnProtocol=0;

    InitProtocolFinder(&SchedIntf, &DTBExtnProtocol);
    TRACE_HOB ("[H1] SEC returned, check HOBs");
    Status = BuildMemHobForFv ();
    if (EFI_ERROR (Status)) {
      return Status;
    }
    TRACE_HOB ("[H2] Chain OK, Info Blk");
    if (BuildGuidDataHob (&gEfiInfoBlkHobGuid, &InfoBlkAddress, sizeof (InfoBlkAddress)) == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
    TRACE_HOB ("[H3] Shared library");
    if (BuildGuidDataHob (&gEfiShLibHobGuid, &ShLibAddress, sizeof (ShLibAddress)) == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
    TRACE_HOB ("[H4] FV base");
    if (BuildGuidDataHob (&gFvDecompressHobGuid, &Data3, sizeof (Data3)) == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
    TRACE_HOB ("[H5] Scheduler");
    if (BuildGuidDataHob (&gEfiSchedIntfGuid, &SchedIntf, sizeof (SchedIntf)) == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
    TRACE_HOB ("[H6] SEC DTB");
    if (BuildGuidDataHob (&gEfiSecDtbGuid, &DTBExtnProtocol, sizeof (DTBExtnProtocol)) == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }

    initialized = 1;
    TRACE_HOB ("[H7] Platform HOBs ready");
  }
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
PlatformPeim(VOID)
{

  BuildFvHob(PcdGet64(PcdFvBaseAddress), PcdGet32(PcdFvSize));

  return InstallPlatformHob ();
}

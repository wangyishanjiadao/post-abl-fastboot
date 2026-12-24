/** Read-only, device-specific DXE initialization trace for socrates. */
#include <Uefi.h>
#include <Pi/PiStatusCode.h>
#include <Guid/EventGroup.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/ReportStatusCodeHandler.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>

// The verifier pins the packaged UFSDxe image. All samples are from its
// own host structure in .data. Never follow MMIO pointers or send commands.
#define HOST_RVA  0x1E540
#define UFS_SIZE  0x21000
#define UFS_STEP  (EFI_SOFTWARE_DXE_BS_DRIVER | EFI_OEM_SPECIFIC | 0x550)
#define LOG_LINE(Text) SerialPortWrite ((UINT8 *)(Text "\r\n"), sizeof (Text "\r\n") - 1)
STATIC CONST EFI_GUID mUfsGuid = {
  0x0d35cd8e, 0x97ea, 0x4f9a, {0x96,0xaf,0x0f,0x0d,0x89,0xf7,0x65,0x67}
};
STATIC EFI_RSC_HANDLER_PROTOCOL *mRouter;
STATIC EFI_EVENT mTimer;
STATIC EFI_HANDLE mHandle;
STATIC VOID *mBase;
STATIC UINTN mTicks;
STATIC BOOLEAN mDone;

STATIC EFI_STATUS EFIAPI
Observe (EFI_STATUS_CODE_TYPE Type, EFI_STATUS_CODE_VALUE Value, UINT32 Instance,
         EFI_GUID *Caller, EFI_STATUS_CODE_DATA *Data);

STATIC VOID EFIAPI
Finish (EFI_EVENT Event, VOID *Context)
{
  mDone = TRUE;
  if (mTimer != NULL) {
    gBS->CloseEvent (mTimer);
    mTimer = NULL;
  }
  mRouter->Unregister (Observe);
  gBS->CloseEvent (Event);
}

STATIC VOID EFIAPI
Sample (EFI_EVENT Event, VOID *Context)
{
  EFI_LOADED_IMAGE_PROTOCOL *Image;
  CONST volatile UINT8 *Host;
  UINT32 Index, Count, Last;
  UINTN Len;
  CHAR8 Line[120];

  if (mDone || mHandle == NULL) {
    return;
  }
  // Never sample an unloaded image or a reused handle.
  if (EFI_ERROR (gBS->HandleProtocol (mHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Image)) ||
      Image->ImageBase != mBase || Image->ImageSize != UFS_SIZE) {
    mDone = TRUE;
    gBS->SetTimer (Event, TimerCancel, 0);
    LOG_LINE ("[UFS] image unavailable");
    return;
  }
  Host = (CONST volatile UINT8 *)mBase + HOST_RVA;
  Index = *(CONST volatile UINT32 *)(Host + 0x3E0);
  Count = *(CONST volatile UINT32 *)(Host + 0x404);
  Last = (Count != 0 && Index < 8) ?
         *(CONST volatile UINT32 *)(Host + 0x3E4 + 4 * ((Index + 7) & 7)) : 0;
  mTicks++;
  Len = AsciiSPrint (
          Line, sizeof (Line),
          "[UFS %02u] S=%u B=%u UIC=%02x N=%u E=%x IS=%08x\r\n",
          (UINT32)mTicks, (UINT32)Host[1],
          (UINT32)(*(CONST volatile UINT64 *)(Host + 8) != 0),
          *(CONST volatile UINT32 *)(Host + 0x468), Count, Last,
          *(CONST volatile UINT32 *)(Host + 0x3C4)
          );
  SerialPortWrite ((UINT8 *)Line, Len);
  if (mTicks == 1) {
    if (EFI_ERROR (gBS->SetTimer (Event, TimerPeriodic, 2500000))) {
      LOG_LINE ("[UFS] periodic timer unavailable");
    }
  } else if (mTicks == 16) {
    gBS->SetTimer (Event, TimerCancel, 0);
  }
}

STATIC EFI_STATUS EFIAPI
Observe (EFI_STATUS_CODE_TYPE Type, EFI_STATUS_CODE_VALUE Value, UINT32 Instance,
         EFI_GUID *Caller, EFI_STATUS_CODE_DATA *Data)
{
  EFI_HANDLE Handle;
  EFI_LOADED_IMAGE_PROTOCOL *Image;
  EFI_DEVICE_PATH_PROTOCOL *Node;
  EFI_GUID File;

  if (mDone || (Type & EFI_STATUS_CODE_TYPE_MASK) != EFI_PROGRESS_CODE) {
    return EFI_SUCCESS;
  }
  // UfsWarm.S reports these before each call, independently of the timer.
  // The serial status code worker also prints the raw code at TPL_HIGH_LEVEL.
  if (mHandle != NULL && Instance == 1 && Value > UFS_STEP && Value <= UFS_STEP + 8) {
    switch (Value - UFS_STEP) {
      case 1: LOG_LINE ("[U1] lock"); break;
      case 2: LOG_LINE ("[U2] open device"); break;
      case 3: LOG_LINE ("[U3] power"); break;
      case 4: LOG_LINE ("[U4] clocks"); break;
      case 5: LOG_LINE ("[U5] Hibern8 exit"); break;
      case 6: LOG_LINE ("[U6] peer query"); break;
      case 7: LOG_LINE ("[U7] start unit"); break;
      case 8: LOG_LINE ("[U8] device info"); break;
    }
    return EFI_SUCCESS;
  }
  if ((Value != (EFI_SOFTWARE_DXE_CORE | EFI_SW_PC_INIT_BEGIN) &&
       Value != (EFI_SOFTWARE_DXE_CORE | EFI_SW_PC_INIT_END)) ||
      Data == NULL || Data->HeaderSize != sizeof (*Data) || Data->Size != sizeof (Handle)) {
    return EFI_SUCCESS;
  }
  CopyMem (&Handle, Data + 1, sizeof (Handle));
  if (Handle == NULL) {
    return EFI_SUCCESS;
  }
  if (Value == (EFI_SOFTWARE_DXE_CORE | EFI_SW_PC_INIT_END)) {
    if (Handle == mHandle) {
      mDone = TRUE;
      gBS->SetTimer (mTimer, TimerCancel, 0);
      LOG_LINE ("[UFS] entry returned");
    }
    return EFI_SUCCESS;
  }
  if (mHandle != NULL ||
      EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiLoadedImageProtocolGuid, (VOID **)&Image)) ||
      Image->ImageBase == NULL || Image->ImageSize != UFS_SIZE || Image->FilePath == NULL) {
    return EFI_SUCCESS;
  }
  for (Node = Image->FilePath; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
    if (DevicePathNodeLength (Node) < sizeof (*Node)) {
      break;
    }
    if (DevicePathType (Node) != MEDIA_DEVICE_PATH ||
        DevicePathSubType (Node) != MEDIA_PIWG_FW_FILE_DP ||
        DevicePathNodeLength (Node) != sizeof (MEDIA_FW_VOL_FILEPATH_DEVICE_PATH)) {
      continue;
    }
    CopyMem (&File, Node + 1, sizeof (File));
    if (CompareGuid (&File, &mUfsGuid)) {
      mHandle = Handle;
      mBase = Image->ImageBase;
      // A stall before the old 250 ms deadline left no sample on screen.
      if (EFI_ERROR (gBS->SetTimer (mTimer, TimerRelative, 100000))) {
        LOG_LINE ("[UFS] timer unavailable");
      } else {
        LOG_LINE ("[UFS] armed 10ms");
      }
      break;
    }
  }
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI
UfsTraceEntry (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_STATUS Status;
  EFI_EVENT End;
  Status = gBS->LocateProtocol (&gEfiRscHandlerProtocolGuid, NULL, (VOID **)&mRouter);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, Sample, NULL, &mTimer);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, Finish, NULL,
                               &gEfiEndOfDxeEventGroupGuid, &End);
  if (!EFI_ERROR (Status)) {
    Status = mRouter->Register (Observe, TPL_CALLBACK);
    if (!EFI_ERROR (Status)) {
      LOG_LINE ("[DIAG-10] UFS trace ready U1-U8");
      return EFI_SUCCESS;
    }
    gBS->CloseEvent (End);
  }
  gBS->CloseEvent (mTimer);
  return Status;
}

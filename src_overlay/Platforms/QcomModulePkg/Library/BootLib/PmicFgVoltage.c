/** Read-only fallback for the socrates OS3.0.304.0.WMKCNXM PmicDxe. */
#include <Library/PmicFgVoltage.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>

// PmicDxe installs this interface at RVA 0x34bd0. QcomChargerDxeLA
// calls the third method with a PMIC index and a five-word status buffer.
typedef struct {
  UINT32 StateOfCharge;
  INT32  CurrentMa;
  UINT32 VoltageMv;
  INT32  Temperature;
  UINT32 PowerOnMv;
} PMIC_FG_STATUS;

typedef struct {
  UINT64 Revision;
  VOID   *Reserved[2];
  EFI_STATUS (EFIAPI *GetBatteryStatus) (UINT32 Device, PMIC_FG_STATUS *Status);
} PMIC_FG_PROTOCOL;

STATIC_ASSERT (sizeof (PMIC_FG_STATUS) == 20, "Unexpected FG status size");
STATIC_ASSERT (OFFSET_OF (PMIC_FG_PROTOCOL, GetBatteryStatus) == 0x18,
               "Unexpected FG method offset");

EFI_STATUS
ReadPmicFgVoltage (OUT UINT32 *VoltageMv, OUT UINT32 *PowerOnMv)
{
  STATIC EFI_GUID FgGuid = {
    0x9aed0312, 0x724a, 0x4209, {0x86, 0x20, 0xf9, 0x3d, 0xe0, 0xbb, 0xd8, 0xfb}
  };
  PMIC_FG_PROTOCOL *Fg = NULL;
  PMIC_FG_STATUS Sample = {0};
  EFI_STATUS Status;

  *VoltageMv = 0;
  *PowerOnMv = 0;
  if (!FixedPcdGetBool (PcdPablPmicFg10019)) {
    return EFI_UNSUPPORTED;
  }
  Status = gBS->LocateProtocol (&FgGuid, NULL, (VOID **)&Fg);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  // Only this build has the independently populated OCV field described
  // below. Check the relative layout at runtime and the PE hash at build time.
  if (Fg == NULL || Fg->Revision != 0x10019 || Fg->GetBatteryStatus == NULL ||
      (UINTN)Fg - (UINTN)Fg->GetBatteryStatus != 0x34BD0 - 0x21440) {
    return EFI_UNSUPPORTED;
  }
  Status = Fg->GetBatteryStatus (0, &Sample);
  if (Status != EFI_SUCCESS && Status != EFI_DEVICE_ERROR) {
    return Status;
  }
  // RVA 0x21440 combines the ADC and current status, then separately
  // samples QBG power-on OCV even if either earlier operation failed.
  // In this pinned build only the successful VBATT path at 0x19374
  // populates VoltageMv. An IBATT error alone must not discard it.
  // The OCV routine clamps invalid/low samples to 3000 mV. Never display
  // this sentinel, or use the snapshot as a live voltage or safety check.
  if (Sample.PowerOnMv > 3000 && Sample.PowerOnMv <= 5000) {
    *PowerOnMv = Sample.PowerOnMv;
  }
  if (Sample.VoltageMv >= 2000 && Sample.VoltageMv <= 5000) {
    *VoltageMv = Sample.VoltageMv;
    return EFI_SUCCESS;
  }
  return EFI_DEVICE_ERROR;
}

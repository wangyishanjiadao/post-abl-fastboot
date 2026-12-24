/** Optional fuel gauge telemetry. Never use this for flash or charging policy. */
#ifndef PABL_PMIC_FG_VOLTAGE_H
#define PABL_PMIC_FG_VOLTAGE_H

#include <Uefi.h>

// Zero denotes no usable measurement. PowerOnMv is an independent snapshot.
EFI_STATUS
ReadPmicFgVoltage (OUT UINT32 *VoltageMv, OUT UINT32 *PowerOnMv);

#endif

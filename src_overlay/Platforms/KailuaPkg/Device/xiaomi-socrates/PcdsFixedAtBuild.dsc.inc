[PcdsFixedAtBuild.common]
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferWidth|1440
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferHeight|3200

  # Display Caller
  gAndromedaPkgTokenSpaceGuid.PcdDisplayCallerExitDisableDisplay|FALSE
  gAndromedaPkgTokenSpaceGuid.PcdDisplayCallerStallBeforeEnable|1000

  # Keep HW watchdog guard disabled on initial bring-up until verified on hardware
  gAndromedaPkgTokenSpaceGuid.PcdBootHwWdogGuard|FALSE

  # Bring-up diagnostic: keep PrePi/DXE logs visible on screen (disable silent boot)
  gAndromedaPkgTokenSpaceGuid.PcdPablEarlyVerboseScreenLog|TRUE
  gAndromedaPkgTokenSpaceGuid.PcdPablPrePiDiagnostics|TRUE

  # Stock boot is 96 MiB in a 192 MiB slot. A host may mirror its footer.
  gAndromedaPkgTokenSpaceGuid.PcdPablPaddedBootImageSize|0x06000000
  gAndromedaPkgTokenSpaceGuid.PcdPablPmicFg10019|TRUE

  # Redmi K60 Pro (socrates) supports NO_AVB (has vbmeta_a/b, no pvmfw, no dataext)
  gQcomTokenSpaceGuid.PcdPablNoAvbSupported|TRUE

  # Smbios Info
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemBrand|"Redmi"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Redmi K60 Pro"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"Redmi K60 Pro"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"22127RK46C"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosBoardModel|"socrates"

  gAndromedaPkgTokenSpaceGuid.PcdSmbiosProcessorModel|"Snapdragon (TM) 8 Gen 2 @ 3.19 GHz"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosProcessorRetailModel|"SM8550"

  gAndromedaPkgTokenSpaceGuid.PcdABLProduct|"socrates"

[PcdsDynamicDefault.common]
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoHorizontalResolution|1440
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoVerticalResolution|3200
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoHorizontalResolution|1440
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoVerticalResolution|3200
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutColumn|180  # = 1440 / EFI_GLYPH_WIDTH(8)
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutRow|168    # = 3200 / EFI_GLYPH_HEIGHT(19)
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutColumn|180       # = 1440 / EFI_GLYPH_WIDTH(8)
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutRow|168         # = 3200 / EFI_GLYPH_HEIGHT(19)

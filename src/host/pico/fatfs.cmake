# FatFs as the RIA builds it, for the firmware and for the tests that model
# it: no exFAT; its volumes, MSC0: to MSC9: and SAVE, which usb/msc.c
# checks; and its locks, which osal/fat/fs.c checks.
set(RP6502_RIA_FATFS_DEFINITIONS
    RP6502_EXFAT=0
    RP6502_FF_VOLUMES=11
    RP6502_FF_LOCK=19
)

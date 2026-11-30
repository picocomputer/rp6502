# FatFs as the MiSTer's firmware builds it, for the firmware and for the
# tests built against its machine.h and drivers.h, as the Pocket's: no
# exFAT; one volume, SAVE, the MiSTer's only drive; a lock for each of its
# eight files, its eight directories and the one fat_names_dir opens,
# which osal/fat/fs.c checks; and no f_mkfs, since there is no format
# command and SAVE: is formatted from its template.
set(RP6502_MISTER_FATFS_DEFINITIONS
    RP6502_EXFAT=0
    RP6502_FF_VOLUMES=1
    RP6502_FF_LOCK=17
    RP6502_FF_MKFS=0
)

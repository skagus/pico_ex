SECTIONS {}
INSERT AFTER .flash_end;
ASSERT(__flash_binary_end <= __fs_partition_start, "Firmware overlaps the NOR filesystem")

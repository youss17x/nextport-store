#!/usr/bin/env python3
"""
100% spec-compliant pure-Python exFAT image builder for PS5 ShadowMount / ShadowMount+.
Packs a PS5 app directory (e.g. PPSA13099/) directly into the root of an exFAT filesystem image.
"""
import math
import os
import struct
import sys

SECTOR_SIZE = 512
CLUSTER_SHIFT = 15  # 32 KiB clusters (32768 bytes = 64 sectors)
CLUSTER_SIZE = 1 << CLUSTER_SHIFT
SECTORS_PER_CLUSTER = CLUSTER_SIZE // SECTOR_SIZE


def exfat_boot_checksum(sectors_bytes: bytes) -> int:
    assert len(sectors_bytes) == 11 * SECTOR_SIZE
    cs = 0
    for i, b in enumerate(sectors_bytes):
        if i in (106, 107, 112):
            continue
        cs = (((cs >> 1) | ((cs & 1) << 31)) + b) & 0xFFFFFFFF
    return cs


def exfat_table_checksum(data: bytes) -> int:
    cs = 0
    for b in data:
        cs = (((cs >> 1) | ((cs & 1) << 31)) + b) & 0xFFFFFFFF
    return cs


def exfat_entry_set_checksum(entries: bytes) -> int:
    cs = 0
    for i, b in enumerate(entries):
        if i in (2, 3):
            continue
        cs = (((cs >> 1) | ((cs & 1) << 15)) + b) & 0xFFFF
    return cs


def exfat_name_hash(name: str) -> int:
    up = name.upper().encode("utf-16-le")
    h = 0
    for b in up:
        h = (((h >> 1) | ((h & 1) << 15)) + b) & 0xFFFF
    return h


def build_upcase_table() -> bytes:
    """Minimal spec-compliant full 65536-entry UTF-16LE up-case table (128 KiB)."""
    out = bytearray(65536 * 2)
    for cp in range(65536):
        ch = chr(cp)
        up = ch.upper()
        if len(up) == 1 and ord(up) < 65536:
            ucp = ord(up)
        else:
            ucp = cp
        struct.pack_into("<H", out, cp * 2, ucp)
    return bytes(out)


def make_entry_set(name: str, is_dir: bool, first_cluster: int, data_len: int) -> bytes:
    u16 = name.encode("utf-16-le")
    n_chars = len(name)
    n_name_entries = max(1, math.ceil(n_chars / 15))
    sec_count = 1 + n_name_entries  # Stream Extension + N File Name entries

    # 0x85 File Directory Entry
    attr = 0x0010 if is_dir else 0x0020
    dos_time = 0x3A810000  # 2026-12-26 00:00:00
    e_file = bytearray(32)
    e_file[0] = 0x85
    e_file[1] = sec_count
    struct.pack_into("<H", e_file, 4, attr)
    struct.pack_into("<III", e_file, 8, dos_time, dos_time, dos_time)

    # 0xC0 Stream Extension Entry
    # GeneralSecondaryFlags: bit0=AllocationPossible(1), bit1=NoFatChain(0 -> use FAT)
    flags = 0x01
    e_stream = bytearray(32)
    e_stream[0] = 0xC0
    e_stream[1] = flags
    e_stream[3] = n_chars
    struct.pack_into("<H", e_stream, 4, exfat_name_hash(name))
    struct.pack_into("<Q", e_stream, 8, data_len)
    struct.pack_into("<I", e_stream, 20, first_cluster if data_len > 0 else 0)
    struct.pack_into("<Q", e_stream, 24, data_len)

    # 0xC1 File Name Entries (15 UTF-16 chars each)
    e_names = bytearray()
    for i in range(n_name_entries):
        en = bytearray(32)
        en[0] = 0xC1
        en[1] = 0x00
        chunk = u16[i * 30 : (i + 1) * 30]
        en[2 : 2 + len(chunk)] = chunk
        e_names += en

    full = bytearray(e_file + e_stream + e_names)
    cs = exfat_entry_set_checksum(full)
    struct.pack_into("<H", full, 2, cs)
    return bytes(full)


def build_exfat(src_dir: str, out_img: str, label: str = "NEXTPORT"):
    # Collect full directory tree
    def scan(d):
        dirs = []
        files = []
        for entry in sorted(os.listdir(d)):
            p = os.path.join(d, entry)
            if os.path.isdir(p):
                dirs.append((entry, scan(p)))
            elif os.path.isfile(p):
                files.append((entry, p, os.path.getsize(p)))
        return {"dirs": dirs, "files": files}

    tree = scan(src_dir)
    upcase_bytes = build_upcase_table()
    upcase_clusters = math.ceil(len(upcase_bytes) / CLUSTER_SIZE)

    # Estimate total clusters needed (add generous headroom)
    def count_clusters(node):
        c = 1  # dir itself (may grow if > 32KiB entries)
        for _, sub in node["dirs"]:
            c += count_clusters(sub)
        for _, _, sz in node["files"]:
            c += max(0, math.ceil(sz / CLUSTER_SIZE))
        return c

    data_clusters = count_clusters(tree)
    # Cluster 2 = bitmap (1 cluster), clusters 3..3+upcase-1 = upcase, next = root dir
    total_clusters = max(128, 2 + upcase_clusters + data_clusters + 64)
    bitmap_bytes_len = math.ceil(total_clusters / 8)
    bitmap_clusters = math.ceil(bitmap_bytes_len / CLUSTER_SIZE)

    fat_offset_sectors = 24
    fat_bytes = (total_clusters + 2) * 4
    fat_length_sectors = math.ceil(fat_bytes / SECTOR_SIZE)
    cluster_heap_offset = math.ceil((fat_offset_sectors + fat_length_sectors) / SECTORS_PER_CLUSTER) * SECTORS_PER_CLUSTER
    volume_length_sectors = cluster_heap_offset + total_clusters * SECTORS_PER_CLUSTER

    # Allocate clusters sequentially starting at cluster 2
    next_cluster = 2
    fat = [0] * (total_clusters + 2)
    fat[0] = 0xFFFFFFF8
    fat[1] = 0xFFFFFFFF
    bitmap = bytearray(bitmap_clusters * CLUSTER_SIZE)

    def alloc_chain(n_cl: int) -> int:
        nonlocal next_cluster
        if n_cl <= 0:
            return 0
        first = next_cluster
        for i in range(n_cl):
            cl = first + i
            fat[cl] = (cl + 1) if (i + 1 < n_cl) else 0xFFFFFFFF
            bit_idx = cl - 2
            bitmap[bit_idx >> 3] |= (1 << (bit_idx & 7))
        next_cluster += n_cl
        return first

    bitmap_cl = alloc_chain(bitmap_clusters)
    upcase_cl = alloc_chain(upcase_clusters)

    cluster_writes = []  # list of (first_cluster, bytes_or_filepath)

    def layout_dir(node, is_root=False):
        entries = bytearray()
        if is_root:
            # 0x83 Volume Label
            ev = bytearray(32)
            ev[0] = 0x83
            lbl_u16 = label[:11].encode("utf-16-le")
            ev[1] = len(label[:11])
            ev[2 : 2 + len(lbl_u16)] = lbl_u16
            entries += ev
            # 0x81 Allocation Bitmap
            eb = bytearray(32)
            eb[0] = 0x81
            eb[1] = 0x00
            struct.pack_into("<I", eb, 20, bitmap_cl)
            struct.pack_into("<Q", eb, 24, bitmap_bytes_len)
            entries += eb
            # 0x82 Up-case Table
            eu = bytearray(32)
            eu[0] = 0x82
            struct.pack_into("<I", eu, 4, exfat_table_checksum(upcase_bytes))
            struct.pack_into("<I", eu, 20, upcase_cl)
            struct.pack_into("<Q", eu, 24, len(upcase_bytes))
            entries += eu

        for dname, sub in node["dirs"]:
            sub_cl, sub_len = layout_dir(sub, is_root=False)
            entries += make_entry_set(dname, True, sub_cl, sub_len)

        for fname, fpath, fsz in node["files"]:
            f_cl = alloc_chain(math.ceil(fsz / CLUSTER_SIZE)) if fsz > 0 else 0
            if fsz > 0:
                cluster_writes.append((f_cl, fpath))
            entries += make_entry_set(fname, False, f_cl, fsz)

        dir_cl_cnt = max(1, math.ceil(len(entries) / CLUSTER_SIZE))
        dir_cl = alloc_chain(dir_cl_cnt)
        padded = bytes(entries) + b"\x00" * (dir_cl_cnt * CLUSTER_SIZE - len(entries))
        cluster_writes.append((dir_cl, padded))
        return dir_cl, dir_cl_cnt * CLUSTER_SIZE

    root_cl, _ = layout_dir(tree, is_root=True)
    assert next_cluster <= total_clusters + 2, "Exceeded cluster estimate"

    # Build 12-sector boot region (sector 0 = VBR, 1..8 = extended boot, 9 = OEM, 10 = reserved, 11 = checksum)
    boot_11 = bytearray(11 * SECTOR_SIZE)
    boot_11[0:3] = b"\xEB\x76\x90"
    boot_11[3:11] = b"EXFAT   "
    struct.pack_into("<Q", boot_11, 64, 0)                      # PartitionOffset
    struct.pack_into("<Q", boot_11, 72, volume_length_sectors)  # VolumeLength
    struct.pack_into("<I", boot_11, 80, fat_offset_sectors)     # FatOffset
    struct.pack_into("<I", boot_11, 84, fat_length_sectors)     # FatLength
    struct.pack_into("<I", boot_11, 88, cluster_heap_offset)    # ClusterHeapOffset
    struct.pack_into("<I", boot_11, 92, total_clusters)         # ClusterCount
    struct.pack_into("<I", boot_11, 96, root_cl)                # FirstClusterOfRootDirectory
    struct.pack_into("<I", boot_11, 100, 0x13099001)            # VolumeSerialNumber
    struct.pack_into("<H", boot_11, 104, 0x0100)                # FileSystemRevision 1.00
    struct.pack_into("<H", boot_11, 106, 0x0000)                # VolumeFlags
    boot_11[108] = 9                                            # BytesPerSectorShift (512)
    boot_11[109] = CLUSTER_SHIFT - 9                            # SectorsPerClusterShift (6 -> 32 KiB)
    boot_11[110] = 1                                            # NumberOfFats
    boot_11[111] = 0x80                                         # DriveSelect
    used_pct = min(100, int((next_cluster - 2) * 100 / total_clusters))
    boot_11[112] = used_pct                                     # PercentInUse
    boot_11[510:512] = b"\x55\xAA"
    # Extended boot signatures at end of sectors 1..8
    for s in range(1, 9):
        boot_11[s * SECTOR_SIZE + 510 : s * SECTOR_SIZE + 512] = b"\x55\xAA"

    bcs = exfat_boot_checksum(bytes(boot_11))
    cs_sector = struct.pack("<I", bcs) * (SECTOR_SIZE // 4)
    boot_region = bytes(boot_11) + cs_sector

    # Write final exFAT image
    img_size = volume_length_sectors * SECTOR_SIZE
    with open(out_img, "wb") as f:
        f.truncate(img_size)
        f.seek(0)
        f.write(boot_region)  # Main boot region (sectors 0..11)
        f.write(boot_region)  # Backup boot region (sectors 12..23)

        # Write FAT table
        f.seek(fat_offset_sectors * SECTOR_SIZE)
        f.write(struct.pack(f"<{len(fat)}I", *fat))

        def cluster_offset(cl: int) -> int:
            return (cluster_heap_offset + (cl - 2) * SECTORS_PER_CLUSTER) * SECTOR_SIZE

        # Write Bitmap & Up-Case Table
        f.seek(cluster_offset(bitmap_cl))
        f.write(bitmap)
        f.seek(cluster_offset(upcase_cl))
        f.write(upcase_bytes)

        # Write all directories & files
        for cl, payload in cluster_writes:
            f.seek(cluster_offset(cl))
            if isinstance(payload, bytes):
                f.write(payload)
            else:
                with open(payload, "rb") as sf:
                    while True:
                        chunk = sf.read(1048576)
                        if not chunk:
                            break
                        f.write(chunk)

    print(f"Built exFAT image: {out_img} ({img_size / 1048576:.2f} MB, {total_clusters} clusters, {next_cluster - 2} used)")


if __name__ == "__main__":
    build_exfat(sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "NEXTPORT")

#!/usr/bin/env python
"""tetra3 / cedar-solve の辞書 (.npz) を、組み込み向けの単一バイナリ (.bin) に変換する。

  python export_db.py <辞書.npz> <出力.bin> [--no-hash16] [--no-largest-edge] [--align 16]

ファイル形式 (リトルエンディアン, 全フィールド4バイト境界):
  [0,128)     ヘッダ  (下の HEADER を参照)
  以降        星表 float32[n_stars][6] = ra, dec, x, y, z, mag   (ra/dec はラジアン)
              パターン表 uint16[n_table][4]  (全て0の行 = 空き)
              key_hash16 uint16[n_table]     (--no-hash16 なら無し)
              largest_edge uint16[n_table]   (float16のビット列, 単位ミリラジアン. --no-largest-edge なら無し)
  各セクションの先頭は --align バイト境界 (既定16)。
  payload_crc32 は、ヘッダの直後からファイル末尾までの zlib.crc32。
KD-tree は保存しない (読み込み側で星表から引く)。star_catalog_IDs も保存しない。
"""
import argparse, struct, sys, zlib
from pathlib import Path
import numpy as np

MAGIC, VERSION, HEADER_SIZE = b'T3DB', 1, 128
F_LINEAR, F_PRESORTED, F_HASH16, F_EDGE = 1, 2, 4, 8
# magic version flags header_size | n_stars n_table num_patterns bins verification_stars pattern_size |
# pattern_max_error min_fov max_fov star_max_mag epoch_pm | off_star off_catalog off_hash16 off_edge | crc total
HEADER = struct.Struct('<4s3I6I5f4I2I')
assert HEADER.size + 44 == HEADER_SIZE


def align_up(n, a):
    return (n + a - 1) // a * a


def build(npz_path, align=16, hash16=True, edge=True):
    import tetra3                                   # cedar-solve (pip install -e . 済みの .venv で実行)
    t3 = tetra3.Tetra3(load_database=Path(npz_path))
    p = t3.database_properties
    st = np.ascontiguousarray(t3.star_table, dtype='<f4')
    cat = np.ascontiguousarray(t3.pattern_catalog, dtype='<u2')
    if int(p['pattern_size']) != 4:
        sys.exit(f"pattern_size={p['pattern_size']} は未対応 (4のみ)")
    if cat.shape[1] != 4 or st.shape[1] != 6:
        sys.exit('想定外の配列形状')
    if len(st) > 65535:
        sys.exit(f'星が {len(st)} 個 : パターン表は uint16 の星番号なので 65535 個までです')
    h16 = np.ascontiguousarray(t3.pattern_key_hashes, dtype='<u2') if (hash16 and t3.pattern_key_hashes is not None) else None
    e16 = (np.ascontiguousarray(t3.pattern_largest_edge, dtype='<f2').view('<u2')
           if (edge and t3.pattern_largest_edge is not None) else None)
    flags = ((F_LINEAR if str(p['hash_table_type']) == 'linear_probe' else 0)
             | (F_PRESORTED if bool(p['presort_patterns']) else 0)
             | (F_HASH16 if h16 is not None else 0) | (F_EDGE if e16 is not None else 0))
    # セクション配置
    sections, off = [], HEADER_SIZE
    offs = {}
    for name, arr in (('star', st), ('catalog', cat), ('hash16', h16), ('edge', e16)):
        if arr is None:
            offs[name] = 0; continue
        off = align_up(off, align); offs[name] = off
        sections.append((off, arr)); off += arr.nbytes
    total = align_up(off, 4)
    payload = bytearray(total - HEADER_SIZE)
    for o, arr in sections:
        payload[o - HEADER_SIZE:o - HEADER_SIZE + arr.nbytes] = arr.tobytes()
    crc = zlib.crc32(bytes(payload)) & 0xffffffff
    mm = lambda x: float(x) if x is not None and np.isfinite(float(x)) else 0.0
    head = HEADER.pack(MAGIC, VERSION, flags, HEADER_SIZE,
                       len(st), len(cat), int(p['num_patterns']), int(p['pattern_bins']),
                       int(p['verification_stars_per_fov']), 4,
                       float(p['pattern_max_error']), mm(p['min_fov']), mm(p['max_fov']),
                       mm(p['star_max_magnitude']), mm(p['epoch_proper_motion']),
                       offs['star'], offs['catalog'], offs['hash16'], offs['edge'], crc, total)
    head += bytes(HEADER_SIZE - len(head))
    return head + bytes(payload), dict(star=st, catalog=cat, hash16=h16, edge=e16), offs, p


def verify(blob, arrays, offs):
    """書き出したバイト列を読み直して、元の配列と一致することを確認する"""
    (magic, ver, flags, hs, n_stars, n_table, *_rest) = HEADER.unpack_from(blob, 0)
    assert magic == MAGIC and ver == VERSION and hs == HEADER_SIZE
    crc_stored = HEADER.unpack_from(blob, 0)[-2]
    assert crc_stored == (zlib.crc32(blob[HEADER_SIZE:]) & 0xffffffff), 'CRC不一致'
    spec = {'star': ('<f4', (n_stars, 6)), 'catalog': ('<u2', (n_table, 4)),
            'hash16': ('<u2', (n_table,)), 'edge': ('<u2', (n_table,))}
    for k, a in arrays.items():
        if a is None: continue
        dt, shape = spec[k]
        back = np.frombuffer(blob, dtype=dt, count=int(np.prod(shape)), offset=offs[k]).reshape(shape)
        assert np.array_equal(back.view(np.uint8), a.view(np.uint8)) if back.dtype != a.dtype else np.array_equal(back, a), k
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('npz'); ap.add_argument('out')
    ap.add_argument('--no-hash16', action='store_true', help='16bitハッシュ(衝突の足切り用)を入れない')
    ap.add_argument('--no-largest-edge', action='store_true', help='最長辺(FOVでの足切り用)を入れない')
    ap.add_argument('--align', type=int, default=16)
    a = ap.parse_args()
    blob, arrays, offs, p = build(a.npz, a.align, not a.no_hash16, not a.no_largest_edge)
    verify(blob, arrays, offs)
    Path(a.out).write_bytes(blob)
    mb = lambda n: f'{n/1e6:7.2f} MB'
    print(f"max_fov={float(p['max_fov']):.1f}° min_fov={float(p['min_fov']):.1f}° 限界等級={float(p['star_max_magnitude']):.2f} "
          f"星={len(arrays['star'])} パターン={int(p['num_patterns'])} 表={len(arrays['catalog'])}行 "
          f"{'linear' if str(p['hash_table_type'])=='linear_probe' else 'quadratic'}_probe")
    for k, label in (('star', '星表'), ('catalog', 'パターン表'), ('hash16', 'key_hash16'), ('edge', 'largest_edge')):
        arr = arrays[k]
        print(f'  {label:13s}', mb(arr.nbytes) if arr is not None else '   (なし)')
    print(f'  {"合計(ファイル)":9s}', mb(len(blob)), f' -> {a.out}')


if __name__ == '__main__':
    main()

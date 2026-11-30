#!/usr/bin/env python3
"""Doc log VML tu HUD 2.8" (CYD) qua cap USB, giai ma ra file .txt de gui cho nguoi ho tro.

Cach dung (Windows/Mac/Linux, can Python 3):
    pip install esptool
    python doc_log_vml.py            # tu tim cong COM
    python doc_log_vml.py COM5       # chi dinh cong

Log nam o 64 KB dau khe firmware KHONG chay (thuong ota_1 = 0x200000; neu chay ota_1 thi o ota_0 = 0x10000).
Script doc ca hai, khe nao co ban ghi hop le thi giai ma. Doc flash KHONG xoa log, HUD van chay binh thuong sau khi rut cap.
Ban ghi 8 byte: [loai][giay 24 bit][d0 d1 d2][0]
  1 goi 0101 ngan (25 byte, 3 byte du lieu "86 A0 xx")   2 goi 0101 29 byte (byte 14, 15, 20 = bien hien tai)
  3 VML noi   4 VML ngat   5 chi dan (d0: 1 re / 2 bien tiep / 3 canh bao, d1d2 = met/10, 0xFFFF = khong co)   0x10 bat HUD
  v14: 6 Bluetooth (d0 = su kien, d1 = ma)   7 toc do (d0 km/h, 255 = chua do; d1 nguon 1 = byte 14-15, 2 = met bien tiep, 3 = GPS)
       8 so goi trong 1 phut (d0 = 0101, d1 = 40FE, d2 = 02FF nhip tim)
  v14: ban ghi va chu XOAY VONG theo sector 4 KB (luon co 1 sector trong truoc dau ghi) -> script sap lai tu cu den moi.
"""
import datetime, os, subprocess, sys, tempfile

SLOTS = {"ota_1": 0x200000, "ota_0": 0x10000}
SIZE = 0x30000            # 64 KB ban ghi + 64 KB chu (v10) + 64 KB anh mau (v12)
NAMES = {1: "goi_ngan", 2: "bien_29B", 3: "NOI", 4: "NGAT", 5: "chi_dan", 6: "BT", 7: "TOC_DO", 8: "GOI/PHUT",
         0x10: "BAT_HUD"}
BT = {1: "ghep doi OK", 2: "ghep doi LOI ma", 3: "ACL noi stat", 4: "ACL ngat ly do", 5: "SPP mo", 7: "SPP dong status",
      8: "HUD tu ngat (VML im 60 s)", 9: "khoi dong lai (giu o VML)", 10: "TU khoi dong lai (Bluetooth ket)",
      11: "TU khoi dong lai (ghep doi loi 2 lan)",
      12: "TU khoi dong lai (ACL 20 s khong mo SPP)"}
SEC = 0x1000


def ring(area, rec):
    """Sap vung vong (64 KB) tu cu den moi. rec=True: ban ghi 8 byte; False: chu."""
    ns = len(area) // SEC
    used = [area[i * SEC] != 0xFF for i in range(ns)]
    if not any(used):
        return b""
    if all(used):                      # log cu (truoc v14) khong xoay vong: doc tu dau
        return area
    e = next((i for i in range(ns) if not used[i] and used[(i - 1) % ns]), None)
    out = b""
    for k in range(ns):
        i = (e + k) % ns
        if used[i]:
            out += area[i * SEC:(i + 1) * SEC]
    if rec:                            # bo o trong (0xFF) trong sector dang ghi
        out = b"".join(out[o:o + 8] for o in range(0, len(out), 8) if out[o] != 0xFF)
    else:
        out = out.replace(b"\xff", b"")
    return out
GUIDE = {1: "re", 2: "bien_tiep", 3: "canh_bao"}


def read_flash(port, addr, out):
    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32"]
    if port:
        cmd += ["--port", port]
    cmd += ["read_flash", hex(addr), hex(SIZE), out]
    subprocess.run(cmd, check=True)


def decode(data):
    rows, bad = [], 0
    for off in range(0, len(data), 8):
        r = data[off:off + 8]
        if len(r) < 8 or r[0] == 0xFF:
            break
        if r[0] not in NAMES:
            bad += 1
            break
        sec = r[1] << 16 | r[2] << 8 | r[3]
        d = r[4:7]
        t = NAMES[r[0]]
        if r[0] == 1:
            info = f"{d[0]:02X} {d[1]:02X} {d[2]:02X}  (byte cuoi = {d[2]})"
        elif r[0] == 2:
            info = f"b14={d[0]} b15={d[1]} BIEN={d[2]}"
        elif r[0] == 5:
            m = d[1] << 8 | d[2]
            info = f"{GUIDE.get(d[0], d[0])} " + ("khong co" if m == 0xFFFF else f"{m * 10} m")
        elif r[0] == 6:
            info = f"{BT.get(d[0], d[0])}" + (f" {d[1]} (0x{d[1]:02X})" if d[0] in (2, 3, 4, 7) else "")
        elif r[0] == 7:
            info = "chua do" if d[0] == 255 else f"{d[0]} km/h (nguon {({1: 'byte 14-15', 2: 'met bien tiep', 3: 'GPS'}).get(d[1], d[1])})"
        elif r[0] == 8:
            info = f"0101={d[0]} 40FE={d[1]} nhip_tim={d[2]}" + ("  <- VML IM" if not d[2] else "")
        elif r[0] == 0x10:
            info = f"=== LAN BAT {d[0] << 8 | d[1]} ==="
        else:
            info = ""
        rows.append(f"{sec:8d}s  {t:9s} {info}")
    return rows, bad


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else None
    tmp = tempfile.mkdtemp()
    best = None
    for name, addr in SLOTS.items():
        f = os.path.join(tmp, name + ".bin")
        print(f"== Doc {name} ({hex(addr)}) ...")
        read_flash(port, addr, f)
        raw = open(f, "rb").read()
        rows, bad = decode(ring(raw[:0x10000], True))
        txt = ring(raw[0x10000:0x20000], False)
        if txt:
            rows.append("")
            rows.append("---- CHU (giay noi-dung): CB canh bao/camera/tram, RE re, CHU chu, LA goi la ----")
            rows += txt.decode("utf-8", "replace").splitlines()
        img = raw[0x20000:0x30000]
        o, k = 0, 0
        while o + 5 <= len(img) and img[o] == ord("J"):
            n = img[o + 3] << 8 | img[o + 4]
            d = img[o + 5:o + 5 + n]
            a = d.find(b"\xff\xd8"); b = d.rfind(b"\xff\xd9")
            nm = f"anh-vml-{name}-{k:02d}-{img[o+1]:02X}{img[o+2]:02X}.jpg"
            if a >= 0 and b > a:
                open(nm, "wb").write(d[a:b + 2])
                rows.append(f"ANH: {nm} ({n} byte)")
            o += 5 + n; k += 1
        print(f"   {len(rows)} ban ghi hop le")
        if rows and not bad and (best is None or len(rows) > len(best[1])):
            best = (name, rows, f)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M")
    out = f"log-vml-28-{stamp}.txt"
    with open(out, "w", encoding="utf-8") as o:
        if not best:
            o.write("Khong thay log VML hop le (HUD chua ghi gi hoac chua co ban v8/v9).\n")
        else:
            o.write(f"Log VML tu khe {best[0]}, {len(best[1])} ban ghi. Cot 1 = giay ke tu luc bat HUD.\n\n")
            o.write("\n".join(best[1]) + "\n")
            raw = f"log-vml-28-{stamp}.bin"
            with open(best[2], "rb") as s, open(raw, "wb") as d:
                d.write(s.read())
            print(f"Ban tho: {raw}")
    print(f"\nXONG: {os.path.abspath(out)}\nGui file nay (va file .bin) cho nguoi ho tro.")


if __name__ == "__main__":
    main()

# LeviXray

Mod Levi Launcher (Minecraft Bedrock 1.26.71, arm64): xray ore. Hanya outline ore yang tembus tembok, warna outline sesuai ore.
Netherite (ancient debris) warnanya RGB berputar.

Ore: coal, iron, copper, gold (+nether gold), redstone, lapis, diamond, emerald, nether quartz, netherite. Semua varian deepslate ikut.

Pengaturan (Mod Menu -> Xray Ore): toggle per ore, jarak scan sampai 200, ketebalan outline, warna tiap ore, kecepatan RGB.
Kalau outline tidak tembus tembok atau hilang, cek isi status.txt di folder config mod dan matikan "Garis solid".

## Build dari HP (GitHub Actions)
1. Buat repo GitHub baru, upload semua isi folder ini (termasuk folder .github).
2. Tab Actions -> Build -> Run workflow.
3. Download artifact LeviXray-levipack -> unzip -> LeviXray.levipack -> import ke Levi Launcher.

Signature dan teknik render dari BedrockTools (MIT).

## Kalau game crash / outline tidak muncul
Cek dua file di folder config mod:
- `trace.txt`: tahap terakhir yang dijalankan. Baris `FAULT ...` artinya kode mod kena fault tapi ditahan (game tidak crash, mod mati sampai game dibuka ulang). Baris `CRASH ...` artinya crash di luar kode mod.
- `status.txt`: signature mana yang ketemu dan jumlah draw garis.
Signature dan offset khusus versi game; tiap update Minecraft biasanya perlu diperbarui (ambil dari BedrockTools).

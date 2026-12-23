# LeviXray

Mod Levi Launcher (Minecraft Bedrock 1.26.6x, arm64): xray ore. Hanya outline ore yang tembus tembok, warna outline sesuai ore.
Netherite (ancient debris) warnanya RGB berputar.

Ore: coal, iron, copper, gold (+nether gold), redstone, lapis, diamond, emerald, nether quartz, netherite. Semua varian deepslate ikut.

Pengaturan (Mod Menu -> Xray Ore): toggle per ore, jarak scan sampai 200, ketebalan outline, warna tiap ore, kecepatan RGB.
Kalau outline tidak tembus tembok atau hilang, cek isi status.txt di folder config mod dan matikan "Garis solid".

## Build dari HP (GitHub Actions)
1. Buat repo GitHub baru, upload semua isi folder ini (termasuk folder .github).
2. Tab Actions -> Build -> Run workflow.
3. Download artifact LeviXray-levipack -> unzip -> LeviXray.levipack -> import ke Levi Launcher.

Signature dan teknik render dari BedrockTools (MIT).

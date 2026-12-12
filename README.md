<h1 align="center">
  <img width="20%" src="https://github.com/user-attachments/assets/fabd9837-fd04-400e-b139-1e844a59a8d0" alt="logo"/>
  
  lambdahook

  [![C++](https://img.shields.io/badge/Language-c++-1a1a1a?style=for-the-badge&logo=c%2B%2B&logoColor=00599c&labelColor=353535)](#)
  [![CMake](https://img.shields.io/badge/Building-CMake-1a1a1a?style=for-the-badge&logo=cmake&logoColor=white&labelColor=353535)](#)
  [![Platform](https://custom-icon-badges.demolab.com/badge/Platform-Windows-1a1a1a?logo=windows&style=for-the-badge&labelColor=353535)](#)
</h1>

Windows cheat for GoldSRC-games updated for 25th Anniversary Update.

Based on [8dcc](https://github.com/8dcc/hl-cheat) and [UnkwUsr](https://github.com/UnkwUsr/hlhax) sources. They didn't want to update the sources, so I did it myself and made some improvements. Also special thanks to [whamemer](https://github.com/whamemer/dod13-client).

> [!WARNING]
> Cheat is under development!
> I’m updating the hooks and features to match the new update for all goldsrc games.
> Also I'm adding smth new 👀.

## Available features

<div align="center">
  <img width="50%" src="https://github.com/user-attachments/assets/eff105e8-921b-40de-a5fa-b3763257ef8b" />
</div>

<h3> only in dod <img src="https://shared.fastly.steamstatic.com/community_assets/images/apps/30/aadc0ce51ff6ba2042d633f8ec033b0de62091d0.jpg" align="top" width="3%">: </h3>

* **Aimbot** (+ PSilent);
* **Bhop**;
* **Chams** (for allies/enemies/hands/all);
* **ESP** (with "enemy_only" setting);
* **NoRecoil** with **NoSpread**;
* **Grenade Warning** (nade prediction);
* **Grenade Tracer**
* **Crosshair overlay**.

<h3> in other goldsrc games (e.g. <img src="https://shared.fastly.steamstatic.com/community_assets/images/apps/10/6b0312cda02f5f777efa2f3318c307ff9acafbb5.jpg" align="top" width="3%">, <img src="https://shared.fastly.steamstatic.com/community_assets/images/apps/70/95be6d131fc61f145797317ca437c9765f24b41c.jpg" align="top" width="3%">, <img src="https://shared.fastly.steamstatic.com/community_assets/images/apps/20/38ea7ebe3c1abbbbf4eabdbef174c41a972102b9.jpg" align="top" width="3%">, <img src="https://shared.fastly.steamstatic.com/community_assets/images/apps/40/c525f76c8bc7353db4fd74b128c4ae2028426c2a.jpg" align="top" width="3%">, <img src="https://shared.fastly.steamstatic.com/community_assets/images/apps/60/98c69e04cd59b838e05cb6980c12c05874c6419e.jpg" align="top" width="3%">): </h3>

* **ESP**;
* **NoRecoil** (ONLY turns off aim punch);
* **Crosshair overlay**.

> [!NOTE]
> If your ESP or Grenade warning works incorrectly in DoD - just press button "M" one/two times.

## How to cheat

On Windows 10 I use `mingw32` with `cmake`. So you need to do this things:

1. Compile [injector.c](injector/inject.c):
```bash
$env:PATH = "C:\msys64\mingw32\bin;$env:PATH"; gcc -O2 -static -o "C:\path\to\lambdahook\injector\inject.exe" "C:\path\to\lambdahook\injector\inject.c"
```

2. Build lambdahook dll:
```bash
$env:PATH = "C:\msys64\mingw32\bin;$env:PATH"; cmake --build "C:\path\to\lambdahook\build"
```

Or download the ready‑made dll of cheat in the [releases](https://github.com/n1xsi/lambdahook/releases) page.

3. Add cheat dll to the same dir as injector

4. Start game

5. Run injector.exe

## Logs
Logs about inject, hooks and some features are written here: `C:\lambdahook-log.txt`

Also you can debug everything about grenade prediction in console (`cv_grenade_esp 2`) or smth about nospread feature (`cv_nospread 2`).

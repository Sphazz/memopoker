# MemoPoker — Video Poker for MemoMind Smart Glasses

A standalone native C (`GlassSDK`) **Video Poker (Jacks or Better)** plugin for MemoMind smart glasses featuring IMU head-tracking controls and an LVGL monochrome UI.

## Controls

- **Turn head left / right:** Move selection across the 5 cards and the rightmost **DEAL** button.
- **Nod head up:**
  - On a card (Hold phase): toggle **HOLD** on/off.
  - On **DEAL**: deal a new hand or draw replacement cards for unheld slots.
- **Button / accessory fallback:** Left/Right moves selection, Up or Primary single-click toggles Hold / activates Deal, Back or Primary long-press (2s) exits.

## Top UI

- **Left:** Current `CREDITS` and `WON` total (`WIN +amount` on winning hands).
- **Right:** Active poker hand type and payout whenever the current hand qualifies (both after initial deal and after draw).

## Build

Requires the MemoMind [Plugin Open Platform](https://github.com/) `GlassSDK`. From inside `GlassSDK/`:

```powershell
python build.py build --project X:\Dev\memomind\memopoker\video_poker
```

This generates `video_poker/.build/video_poker/video_poker.gmp` along with its matching review attachments.

## Install on Glasses

1. Open MemoMind Desktop Studio and click **Import package** to load `video_poker.gmp` (leave the Phone plugin unselected).
2. On your phone (same Wi-Fi/LAN, glasses connected), open the MemoMind App → **Settings → Memo Lab → Developer Workbench → Scan to open app**.
3. Scan the QR code shown in Studio to transfer and launch **GM Video Poker** on your glasses.

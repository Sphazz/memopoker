# Video Poker (Jacks or Better)

A standalone MemoMind smart glasses Video Poker plugin using IMU head tracking
and the shared Host LVGL UI.

## Controls

- **Turn head left / right**: Move selection across the 5 cards and the rightmost **DEAL** button.
- **Nod head up**:
  - On a card (during the Hold phase): toggle **HOLD** on or off.
  - On the **DEAL** button: deal a new 5-card hand, or draw replacements for non-held cards.
- **Accessory / button fallback**: Left/Right moves selection, Up or Primary single-click toggles Hold / activates Deal, Back or Primary long-press (2s) exits.

## Top UI

- Left: Current **CREDITS** and **WON** / **WIN +amount**.
- Right: Active poker hand rank and payout whenever the current hand qualifies (both after initial deal and after draw).

## Paytable (9/6 Jacks or Better, 5-credit bet)

| Hand | Multiplier | Payout (5-credit bet) |
| --- | --- | --- |
| Royal Flush | 250x | 1250 |
| Straight Flush | 50x | 250 |
| Four of a Kind | 25x | 125 |
| Full House | 9x | 45 |
| Flush | 6x | 30 |
| Straight | 4x | 20 |
| Three of a Kind | 3x | 15 |
| Two Pair | 2x | 10 |
| Jacks or Better | 1x | 5 |

## Build and Studio preview

From `GlassSDK/`:

```powershell
python build.py build --example game/video_poker
```

This is a **glasses-only** plugin. In Desktop Studio, refresh the workspace,
select **GM Video Poker** (`com.gm.game.video_poker`), and **disable/clear the
phone component** (no phone companion is needed).

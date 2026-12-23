#ifndef VIDEO_POKER_LOGIC_H
#define VIDEO_POKER_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#define VP_DECK_SIZE 52U
#define VP_HAND_SIZE 5U
#define VP_SLOT_DEAL 5U
#define VP_SLOT_BET_PLUS 6U
#define VP_SLOT_BET_MINUS 7U
#define VP_SLOT_BET_MAX 8U
#define VP_SLOT_BET_MIN 9U
#define VP_SLOT_COUNT 10U /* 0..4 = cards, 5 = Deal, 6..9 = +5, -5, MAX, MIN */

#define VP_START_CREDITS 100U
#define VP_MIN_BET 5U
#define VP_MAX_BET 50U
#define VP_BET_STEP 5U

typedef enum {
    VP_SUIT_SPADES = 0,
    VP_SUIT_HEARTS = 1,
    VP_SUIT_DIAMONDS = 2,
    VP_SUIT_CLUBS = 3
} vp_suit_t;

typedef enum {
    VP_HAND_NONE = 0,
    VP_HAND_JACKS_OR_BETTER = 1,
    VP_HAND_TWO_PAIR = 2,
    VP_HAND_THREE_OF_A_KIND = 3,
    VP_HAND_STRAIGHT = 4,
    VP_HAND_FLUSH = 5,
    VP_HAND_FULL_HOUSE = 6,
    VP_HAND_FOUR_OF_A_KIND = 7,
    VP_HAND_STRAIGHT_FLUSH = 8,
    VP_HAND_ROYAL_FLUSH = 9
} vp_hand_rank_t;

typedef enum {
    VP_PHASE_READY = 0,  /* Before first deal */
    VP_PHASE_HOLD = 1,   /* Initial 5 cards dealt; select holds then Deal */
    VP_PHASE_RESULT = 2  /* Final hand evaluated; press Deal for next hand */
} vp_phase_t;

typedef struct {
    uint8_t deck[VP_DECK_SIZE];
    uint8_t deck_pos;
    uint8_t hand[VP_HAND_SIZE];
    bool held[VP_HAND_SIZE];
    uint8_t cursor; /* 0..4 cards, 5=Deal, 6=+5, 7=-5, 8=MAX, 9=MIN */
    uint8_t deal_return_card; /* Card (0 or 4) to return to when leaving DEAL */
    vp_phase_t phase;
    vp_hand_rank_t current_rank;
    uint32_t bet;
    uint32_t credits;
    uint32_t last_win;
    uint32_t total_won;
    uint32_t rng_state;
} vp_state_t;

/* Card encoding: 0..51 where suit = card / 13 (0..3), rank = card % 13 (0=2 .. 12=A). */
static inline uint8_t vp_card_suit(uint8_t card)
{
    return (uint8_t)(card / 13U);
}

static inline uint8_t vp_card_rank(uint8_t card)
{
    return (uint8_t)(card % 13U);
}

static inline const char *vp_rank_str(uint8_t rank)
{
    static const char *const k_ranks[13] = {
        "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K", "A"
    };
    return rank < 13U ? k_ranks[rank] : "?";
}

static inline const char *vp_suit_letter(uint8_t suit)
{
    static const char *const k_suits[4] = { "S", "H", "D", "C" };
    return suit < 4U ? k_suits[suit] : "?";
}

static inline const char *vp_hand_name(vp_hand_rank_t rank)
{
    switch (rank) {
    case VP_HAND_ROYAL_FLUSH:
        return "ROYAL FLUSH";
    case VP_HAND_STRAIGHT_FLUSH:
        return "STRAIGHT FLUSH";
    case VP_HAND_FOUR_OF_A_KIND:
        return "FOUR OF A KIND";
    case VP_HAND_FULL_HOUSE:
        return "FULL HOUSE";
    case VP_HAND_FLUSH:
        return "FLUSH";
    case VP_HAND_STRAIGHT:
        return "STRAIGHT";
    case VP_HAND_THREE_OF_A_KIND:
        return "THREE OF A KIND";
    case VP_HAND_TWO_PAIR:
        return "TWO PAIR";
    case VP_HAND_JACKS_OR_BETTER:
        return "JACKS OR BETTER";
    default:
        return "";
    }
}

/* Standard 9/6 Jacks or Better payout multiplier per unit bet. */
static inline uint32_t vp_payout_for_rank(vp_hand_rank_t rank, uint32_t bet)
{
    static const uint16_t k_mult[10] = {
        0U,   /* NONE */
        1U,   /* JACKS OR BETTER */
        2U,   /* TWO PAIR */
        3U,   /* THREE OF A KIND */
        4U,   /* STRAIGHT */
        6U,   /* FLUSH */
        9U,   /* FULL HOUSE */
        25U,  /* FOUR OF A KIND */
        50U,  /* STRAIGHT FLUSH */
        250U  /* ROYAL FLUSH */
    };
    uint32_t idx = (uint32_t)rank;
    if (idx >= 10U) return 0U;
    return (uint32_t)k_mult[idx] * bet;
}

static inline vp_hand_rank_t vp_evaluate_hand(const uint8_t hand[VP_HAND_SIZE])
{
    uint8_t rank_counts[13] = {0};
    uint8_t suit_counts[4] = {0};
    uint8_t i;
    bool is_flush = false;
    bool is_straight = false;
    bool is_royal = false;
    uint8_t pairs = 0U;
    uint8_t high_pairs = 0U;
    bool has_three = false;
    bool has_four = false;
    uint16_t rank_mask = 0U;

    for (i = 0U; i < VP_HAND_SIZE; ++i) {
        uint8_t r = vp_card_rank(hand[i]);
        uint8_t s = vp_card_suit(hand[i]);
        if (r < 13U) {
            rank_counts[r]++;
            rank_mask |= (uint16_t)(UINT16_C(1) << r);
        }
        if (s < 4U) {
            suit_counts[s]++;
        }
    }

    for (i = 0U; i < 4U; ++i) {
        if (suit_counts[i] == VP_HAND_SIZE) {
            is_flush = true;
            break;
        }
    }

    for (i = 0U; i < 13U; ++i) {
        if (rank_counts[i] == 4U) {
            has_four = true;
        } else if (rank_counts[i] == 3U) {
            has_three = true;
        } else if (rank_counts[i] == 2U) {
            pairs++;
            if (i >= 9U) { /* 9=J, 10=Q, 11=K, 12=A */
                high_pairs++;
            }
        }
    }

    /* Check straight: 5 distinct consecutive ranks or A-2-3-4-5 wheel. */
    if (!has_four && !has_three && pairs == 0U) {
        uint8_t start;
        for (start = 0U; start <= 8U; ++start) {
            uint16_t window = (uint16_t)(UINT16_C(0x1F) << start);
            if (rank_mask == window) {
                is_straight = true;
                if (start == 8U) { /* 10, J, Q, K, A */
                    is_royal = true;
                }
                break;
            }
        }
        /* Wheel straight: A (12), 2 (0), 3 (1), 4 (2), 5 (3) */
        if (rank_mask == (UINT16_C(0x000F) | (UINT16_C(1) << 12))) {
            is_straight = true;
        }
    }

    if (is_flush && is_royal) return VP_HAND_ROYAL_FLUSH;
    if (is_flush && is_straight) return VP_HAND_STRAIGHT_FLUSH;
    if (has_four) return VP_HAND_FOUR_OF_A_KIND;
    if (has_three && pairs == 1U) return VP_HAND_FULL_HOUSE;
    if (is_flush) return VP_HAND_FLUSH;
    if (is_straight) return VP_HAND_STRAIGHT;
    if (has_three) return VP_HAND_THREE_OF_A_KIND;
    if (pairs == 2U) return VP_HAND_TWO_PAIR;
    if (high_pairs == 1U) return VP_HAND_JACKS_OR_BETTER;
    return VP_HAND_NONE;
}

static inline uint32_t vp_next_rand(vp_state_t *state, uint32_t external_seed)
{
    state->rng_state ^= external_seed;
    if (state->rng_state == 0U) state->rng_state = UINT32_C(0xA5A55A5A);
    state->rng_state = state->rng_state * UINT32_C(1664525) +
                       UINT32_C(1013904223);
    return state->rng_state;
}

static inline void vp_shuffle_deck(vp_state_t *state, uint32_t entropy)
{
    uint8_t i;
    for (i = 0U; i < VP_DECK_SIZE; ++i) {
        state->deck[i] = i;
    }
    for (i = VP_DECK_SIZE - 1U; i > 0U; --i) {
        uint32_t r = vp_next_rand(state, entropy ^ (uint32_t)i);
        uint8_t j = (uint8_t)(r % ((uint32_t)i + 1U));
        uint8_t tmp = state->deck[i];
        state->deck[i] = state->deck[j];
        state->deck[j] = tmp;
        entropy = 0U;
    }
    state->deck_pos = 0U;
}

static inline void vp_init(vp_state_t *state, uint32_t seed)
{
    uint8_t i;
    state->rng_state = seed != 0U ? seed : UINT32_C(0x504F4B52);
    state->bet = VP_MIN_BET;
    state->credits = VP_START_CREDITS;
    state->last_win = 0U;
    state->total_won = 0U;
    state->cursor = VP_SLOT_DEAL;
    state->deal_return_card = VP_HAND_SIZE - 1U;
    state->phase = VP_PHASE_READY;
    state->current_rank = VP_HAND_NONE;
    state->deck_pos = 0U;
    for (i = 0U; i < VP_HAND_SIZE; ++i) {
        state->hand[i] = 0U;
        state->held[i] = false;
    }
}

static inline void vp_move_cursor(vp_state_t *state, int8_t delta)
{
    int8_t step;
    int8_t count;
    if (delta == 0) return;
    step = delta > 0 ? 1 : -1;
    count = delta > 0 ? delta : (int8_t)(-delta);

    while (count-- > 0) {
        if (step < 0) {
            if (state->cursor == 0U) {
                /* First card + left -> jump to DEAL and remember first card. */
                state->deal_return_card = 0U;
                state->cursor = VP_SLOT_DEAL;
            } else if (state->cursor == VP_SLOT_DEAL) {
                /* Leaving DEAL to the left returns to whichever edge card entered it. */
                state->cursor = state->deal_return_card < VP_HAND_SIZE
                    ? state->deal_return_card : (uint8_t)(VP_HAND_SIZE - 1U);
            } else {
                state->cursor--;
            }
        } else {
            if (state->cursor == VP_HAND_SIZE - 1U) {
                /* Last card + right -> jump to DEAL and remember last card. */
                state->deal_return_card = VP_HAND_SIZE - 1U;
                state->cursor = VP_SLOT_DEAL;
            } else if (state->cursor + 1U < VP_SLOT_COUNT) {
                state->cursor++;
            }
        }
    }
}

static inline bool vp_adjust_bet(vp_state_t *state, uint8_t slot)
{
    uint32_t next = state->bet;
    if (state->phase == VP_PHASE_HOLD) return false;
    if (slot == VP_SLOT_BET_PLUS) {
        next = state->bet + VP_BET_STEP;
        if (next > VP_MAX_BET) next = VP_MAX_BET;
    } else if (slot == VP_SLOT_BET_MINUS) {
        next = state->bet > VP_MIN_BET + VP_BET_STEP
            ? state->bet - VP_BET_STEP : VP_MIN_BET;
    } else if (slot == VP_SLOT_BET_MAX) {
        next = VP_MAX_BET;
    } else if (slot == VP_SLOT_BET_MIN) {
        next = VP_MIN_BET;
    } else {
        return false;
    }
    if (next < VP_MIN_BET) next = VP_MIN_BET;
    if (next > VP_MAX_BET) next = VP_MAX_BET;
    if (next == state->bet) return false;
    state->bet = next;
    return true;
}

/* Returns true if game state changed. */
static inline bool vp_activate_cursor(vp_state_t *state, uint32_t entropy)
{
    uint8_t i;
    if (state->cursor < VP_HAND_SIZE) {
        if (state->phase != VP_PHASE_HOLD) return false;
        state->held[state->cursor] = !state->held[state->cursor];
        return true;
    }

    if (state->cursor >= VP_SLOT_BET_PLUS && state->cursor <= VP_SLOT_BET_MIN) {
        return vp_adjust_bet(state, state->cursor);
    }

    /* Cursor is on Deal button (slot 5). */
    if (state->phase == VP_PHASE_READY || state->phase == VP_PHASE_RESULT) {
        if (state->bet < VP_MIN_BET) state->bet = VP_MIN_BET;
        if (state->bet > VP_MAX_BET) state->bet = VP_MAX_BET;
        if (state->credits < state->bet) {
            state->credits = VP_START_CREDITS;
        }
        state->credits -= state->bet;
        state->last_win = 0U;
        vp_shuffle_deck(state, entropy);
        for (i = 0U; i < VP_HAND_SIZE; ++i) {
            state->hand[i] = state->deck[state->deck_pos++];
            state->held[i] = false;
        }
        state->current_rank = vp_evaluate_hand(state->hand);
        state->phase = VP_PHASE_HOLD;
        state->cursor = 0U; /* Start selection on the first card for quick holds */
        return true;
    }

    /* VP_PHASE_HOLD -> draw replacements for non-held cards and score. */
    for (i = 0U; i < VP_HAND_SIZE; ++i) {
        if (!state->held[i] && state->deck_pos < VP_DECK_SIZE) {
            state->hand[i] = state->deck[state->deck_pos++];
        }
        state->held[i] = false;
    }
    state->current_rank = vp_evaluate_hand(state->hand);
    state->last_win = vp_payout_for_rank(state->current_rank, state->bet);
    state->credits += state->last_win;
    state->total_won += state->last_win;
    state->phase = VP_PHASE_RESULT;
    return true;
}

#endif /* VIDEO_POKER_LOGIC_H */

#include "call_ui.h"

#include "gm_plugin_extensions.h"
#include "gm_plugin_libc.h"
#include "gm_plugin_lvgl_api.h"
#include "poker_logic.h"
#include "poker_sprites.h"

static example_call_ui_t s_call_ui;

/* IMU head-tracking thresholds tuned to MemoMind glasses (matching sokoban/snake). */
#define FRAME_MS 25U
#define VERTICAL_TRIGGER_THRESHOLD 55
#define VERTICAL_RETURN_THRESHOLD 25
#define HORIZONTAL_TRIGGER_THRESHOLD 40
#define HORIZONTAL_RETURN_THRESHOLD 20
#define GYRO_RELEASE_THRESHOLD 20
#define REARM_QUIET_MS 100U
#define REARM_STILL_FALLBACK_MS 400U
#define GESTURE_DEDUP_MS 250U
#define EXIT_HOLD_MS 2000U

/* Layout margins and minimum usable bounds. */
#define SIDE_MARGIN 10
#define TOP_BAR_Y 6
#define TOP_BAR_H 48
#define FOOTER_H 26
#define SLOT_GAP 8
#define HOLD_BADGE_H 20
#define HOLD_BADGE_GAP 4
#define CURSOR_H 20
#define SELECTED_LIFT_Y 8
#define MIN_SLOT_W 44
#define MIN_CARD_H 76

typedef enum {
    IMU_DIR_NONE = 0,
    IMU_DIR_UP = 1,
    IMU_DIR_RIGHT = 2,
    IMU_DIR_DOWN = 3,
    IMU_DIR_LEFT = 4
} imu_dir_t;

typedef struct {
    const gm_plugin_host_api_t *host;
    const gm_plugin_lvgl_api_t *ui;
    const gm_plugin_libc_extension_api_t *libc;
    const gm_plugin_random_extension_api_t *random_api;
    bool has_lvgl_images;
    bool has_imu_events;

    /* Root and top bar UI */
    gm_plugin_lvgl_obj_t *root;
    gm_plugin_lvgl_obj_t *top_bar;
    gm_plugin_lvgl_obj_t *credits_label;
    gm_plugin_lvgl_obj_t *hand_label;

    /* 5 cards + HOLD badges */
    gm_plugin_lvgl_obj_t *hold_badges[VP_HAND_SIZE];
    gm_plugin_lvgl_obj_t *hold_labels[VP_HAND_SIZE];
    gm_plugin_lvgl_obj_t *cards[VP_HAND_SIZE];
    gm_plugin_lvgl_obj_t *card_top_labels[VP_HAND_SIZE];
    gm_plugin_lvgl_obj_t *card_center_labels[VP_HAND_SIZE];
    gm_plugin_lvgl_obj_t *card_suit_images[VP_HAND_SIZE];
    gm_plugin_lvgl_obj_t *card_bottom_labels[VP_HAND_SIZE];

    /* 6th slot: DEAL button */
    gm_plugin_lvgl_obj_t *deal_btn;
    gm_plugin_lvgl_obj_t *deal_title;
    gm_plugin_lvgl_obj_t *deal_sub;

    /* Cursor indicator, footer, and long-press exit arc */
    gm_plugin_lvgl_obj_t *cursor_label;
    gm_plugin_lvgl_obj_t *help_label;
    gm_plugin_lvgl_obj_t *exit_arc;

    /* Computed geometry from host->display_get_info() */
    int16_t screen_w;
    int16_t screen_h;
    int16_t slot_w;
    int16_t card_h;
    int16_t card_y;
    int16_t deal_h;
    int16_t deal_y;
    int16_t slots_left;

    /* Game state */
    vp_state_t poker;

    /* IMU head-tracking state */
    uint32_t frame_accumulator;
    uint32_t last_horz_ms;
    uint32_t last_up_ms;
    uint32_t exit_hold_ms;
    uint16_t rearm_quiet_ms;
    uint16_t still_no_return_ms;
    imu_dir_t last_dir;
    bool imu_armed;
    bool return_seen;
    bool holding_exit;
} video_poker_t;

static video_poker_t game;

#define num gm_plugin_lvgl_style_number
#define col gm_plugin_lvgl_style_color

static void set_style(video_poker_t *self, gm_plugin_lvgl_obj_t *obj,
                      gm_plugin_lvgl_style_prop_t prop,
                      gm_plugin_lvgl_style_value_t value)
{
    self->ui->style_set(obj, prop, value, GM_PLUGIN_LVGL_SELECTOR_MAIN);
}

static void style_box(video_poker_t *self, gm_plugin_lvgl_obj_t *obj,
                      uint8_t fill, uint8_t border_color, uint8_t border_w,
                      uint8_t radius)
{
    set_style(self, obj, GM_PLUGIN_LVGL_STYLE_BG_COLOR, col(fill));
    set_style(self, obj, GM_PLUGIN_LVGL_STYLE_BG_OPA, num(255));
    set_style(self, obj, GM_PLUGIN_LVGL_STYLE_BORDER_COLOR, col(border_color));
    set_style(self, obj, GM_PLUGIN_LVGL_STYLE_BORDER_OPA, num(255));
    set_style(self, obj, GM_PLUGIN_LVGL_STYLE_BORDER_WIDTH, num(border_w));
    set_style(self, obj, GM_PLUGIN_LVGL_STYLE_RADIUS, num(radius));
    set_style(self, obj, GM_PLUGIN_LVGL_STYLE_PAD_TOP, num(0));
    set_style(self, obj, GM_PLUGIN_LVGL_STYLE_PAD_BOTTOM, num(0));
    set_style(self, obj, GM_PLUGIN_LVGL_STYLE_PAD_LEFT, num(0));
    set_style(self, obj, GM_PLUGIN_LVGL_STYLE_PAD_RIGHT, num(0));
    self->ui->obj_clear_flag(obj, GM_PLUGIN_LVGL_FLAG_SCROLLABLE);
}

static uint32_t gather_entropy(video_poker_t *self)
{
    uint32_t seed = self->host->monotonic_ms();
    gm_plugin_imu_sample_t imu;
    if (self->random_api != NULL && self->random_api->get_u32 != NULL) {
        seed ^= self->random_api->get_u32();
    }
    if (self->host->imu_read(&imu) == GM_PLUGIN_OK) {
        seed ^= ((uint32_t)(uint16_t)imu.gyro_raw[0] << 16) ^
                (uint32_t)(uint16_t)imu.gyro_raw[1] ^
                ((uint32_t)(uint16_t)imu.accel_raw[2] << 8);
    }
    return seed;
}

static int16_t slot_x(const video_poker_t *self, uint8_t slot)
{
    return (int16_t)(self->slots_left + (int16_t)slot * (self->slot_w + SLOT_GAP));
}

static void render_top_bar(video_poker_t *self)
{
    char left_text[48];
    char right_text[48];
    const vp_state_t *p = &self->poker;
    uint8_t right_color = 0xB0U;

    if (p->phase == VP_PHASE_RESULT && p->last_win > 0U) {
        self->libc->snprintf(left_text, sizeof(left_text),
                             "CREDITS %u   WIN +%u",
                             (unsigned int)p->credits,
                             (unsigned int)p->last_win);
    } else {
        self->libc->snprintf(left_text, sizeof(left_text),
                             "CREDITS %u   WON %u",
                             (unsigned int)p->credits,
                             (unsigned int)p->total_won);
    }
    self->ui->label_set_text(self->credits_label, left_text);

    if (p->phase == VP_PHASE_READY) {
        self->libc->snprintf(right_text, sizeof(right_text),
                             "BET %u  -  SELECT DEAL",
                             (unsigned int)VP_BET_AMOUNT);
        right_color = 0xC0U;
    } else if (p->phase == VP_PHASE_HOLD) {
        if (p->current_rank != VP_HAND_NONE) {
            uint32_t preview = vp_payout_for_rank(p->current_rank, VP_BET_AMOUNT);
            self->libc->snprintf(right_text, sizeof(right_text),
                                 "%s (+%u)",
                                 vp_hand_name(p->current_rank),
                                 (unsigned int)preview);
            right_color = 0xFFU;
        } else {
            self->libc->snprintf(right_text, sizeof(right_text),
                                 "BET %u  -  HOLD OR DEAL",
                                 (unsigned int)VP_BET_AMOUNT);
            right_color = 0xA0U;
        }
    } else {
        /* VP_PHASE_RESULT */
        if (p->current_rank != VP_HAND_NONE) {
            self->libc->snprintf(right_text, sizeof(right_text),
                                 "%s  +%u!",
                                 vp_hand_name(p->current_rank),
                                 (unsigned int)p->last_win);
            right_color = 0xFFU;
        } else {
            self->libc->snprintf(right_text, sizeof(right_text),
                                 "NO WIN  -  DEAL AGAIN");
            right_color = 0x90U;
        }
    }

    self->ui->label_set_text(self->hand_label, right_text);
    set_style(self, self->hand_label, GM_PLUGIN_LVGL_STYLE_TEXT_COLOR,
              col(right_color));
}

static void render_cards_and_deal(video_poker_t *self)
{
    const vp_state_t *p = &self->poker;
    uint8_t i;
    int16_t cx;

    for (i = 0U; i < VP_HAND_SIZE; ++i) {
        bool selected = (p->cursor == i);
        bool held = (p->phase == VP_PHASE_HOLD && p->held[i]);
        int16_t x = slot_x(self, i);
        int16_t y = selected ? (int16_t)(self->card_y - SELECTED_LIFT_Y)
                             : self->card_y;
        uint8_t fill = 0x10U;
        uint8_t border_c = 0x70U;
        uint8_t border_w = 1U;

        if (selected) {
            fill = held ? 0x38U : 0x24U;
            border_c = 0xFFU;
            border_w = 4U;
        } else if (held) {
            fill = 0x2CU;
            border_c = 0xD0U;
            border_w = 2U;
        } else if (p->phase == VP_PHASE_RESULT && p->last_win > 0U) {
            fill = 0x1CU;
            border_c = 0xC0U;
            border_w = 2U;
        }

        self->ui->obj_set_pos(self->cards[i], x, y);
        style_box(self, self->cards[i], fill, border_c, border_w, 6U);

        /* HOLD badge above the card */
        self->ui->obj_set_pos(self->hold_badges[i], x,
                              (int16_t)(y - HOLD_BADGE_H - HOLD_BADGE_GAP));
        if (held) {
            self->ui->obj_clear_flag(self->hold_badges[i],
                                     GM_PLUGIN_LVGL_FLAG_HIDDEN);
        } else {
            self->ui->obj_add_flag(self->hold_badges[i],
                                   GM_PLUGIN_LVGL_FLAG_HIDDEN);
        }

        if (p->phase == VP_PHASE_READY) {
            self->ui->label_set_text(self->card_top_labels[i], "");
            self->ui->label_set_text(self->card_bottom_labels[i], "");
            if (self->card_suit_images[i] != NULL) {
                self->ui->obj_add_flag(self->card_suit_images[i],
                                       GM_PLUGIN_LVGL_FLAG_HIDDEN);
            }
            self->ui->obj_clear_flag(self->card_center_labels[i],
                                     GM_PLUGIN_LVGL_FLAG_HIDDEN);
            self->ui->label_set_text(self->card_center_labels[i], "?");
        } else {
            uint8_t card = p->hand[i];
            uint8_t rank = vp_card_rank(card);
            uint8_t suit = vp_card_suit(card);
            char corner[8];

            self->ui->label_set_text(self->card_top_labels[i],
                                     vp_rank_str(rank));
            self->libc->snprintf(corner, sizeof(corner), "%s%s",
                                 vp_rank_str(rank), vp_suit_letter(suit));
            self->ui->label_set_text(self->card_bottom_labels[i], corner);

            if (self->card_suit_images[i] != NULL) {
                gm_plugin_lvgl_image_dsc_t dsc = {0};
                dsc.struct_size = sizeof(dsc);
                dsc.width = VP_SUIT_ICON_W;
                dsc.height = VP_SUIT_ICON_H;
                dsc.format = GM_PLUGIN_LVGL_IMAGE_INDEXED_4BIT;
                dsc.data = vp_suit_sprite(suit);
                dsc.data_size = VP_SUIT_ICON_BYTES;
                (void)self->ui->image_set_source(self->card_suit_images[i], &dsc);
                self->ui->obj_clear_flag(self->card_suit_images[i],
                                         GM_PLUGIN_LVGL_FLAG_HIDDEN);
                self->ui->obj_add_flag(self->card_center_labels[i],
                                       GM_PLUGIN_LVGL_FLAG_HIDDEN);
            } else {
                self->ui->obj_clear_flag(self->card_center_labels[i],
                                         GM_PLUGIN_LVGL_FLAG_HIDDEN);
                self->ui->label_set_text(self->card_center_labels[i],
                                         vp_suit_letter(suit));
            }
        }
    }

    /* DEAL button (slot 5, rightmost) */
    {
        bool deal_selected = (p->cursor == VP_SLOT_DEAL);
        int16_t dx = slot_x(self, VP_SLOT_DEAL);
        int16_t dy = deal_selected ? (int16_t)(self->deal_y - SELECTED_LIFT_Y)
                                   : self->deal_y;
        uint8_t fill = deal_selected ? 0xE0U : 0x20U;
        uint8_t text_c = deal_selected ? 0x00U : 0xFFU;
        uint8_t border_c = deal_selected ? 0xFFU : 0x90U;
        uint8_t border_w = deal_selected ? 4U : 2U;

        self->ui->obj_set_pos(self->deal_btn, dx, dy);
        style_box(self, self->deal_btn, fill, border_c, border_w, 8U);
        set_style(self, self->deal_title, GM_PLUGIN_LVGL_STYLE_TEXT_COLOR,
                  col(text_c));
        set_style(self, self->deal_sub, GM_PLUGIN_LVGL_STYLE_TEXT_COLOR,
                  col(deal_selected ? 0x20U : 0xB0U));
        self->ui->label_set_text(self->deal_title, "DEAL");
        self->ui->label_set_text(self->deal_sub,
                                 p->phase == VP_PHASE_HOLD ? "DRAW" : "NEW");
    }

    /* Selection arrow under the active slot */
    cx = slot_x(self, p->cursor);
    self->ui->obj_set_pos(self->cursor_label, cx,
                          (int16_t)(self->card_y + self->card_h + 4));
}

static void render_all(video_poker_t *self)
{
    render_top_bar(self);
    render_cards_and_deal(self);
}

static void handle_move(video_poker_t *self, int8_t delta)
{
    uint8_t before = self->poker.cursor;
    vp_move_cursor(&self->poker, delta);
    if (self->poker.cursor != before) {
        render_cards_and_deal(self);
    }
}

static void handle_nod_up(video_poker_t *self)
{
    if (vp_activate_cursor(&self->poker, gather_entropy(self))) {
        render_all(self);
    }
}

static void reset_imu_recognizer(video_poker_t *self)
{
    self->imu_armed = true;
    self->return_seen = false;
    self->rearm_quiet_ms = 0U;
    self->still_no_return_ms = 0U;
    self->last_dir = IMU_DIR_NONE;
    self->frame_accumulator = 0U;
}

static bool classify_imu(int32_t gyro_x, int32_t gyro_y, int32_t gyro_z,
                         imu_dir_t *direction)
{
    int32_t horizontal = gyro_x - gyro_y;
    int32_t abs_horizontal = horizontal < 0 ? -horizontal : horizontal;
    int32_t abs_z = gyro_z < 0 ? -gyro_z : gyro_z;
    if (abs_z >= VERTICAL_TRIGGER_THRESHOLD && abs_z > abs_horizontal) {
        *direction = gyro_z > 0 ? IMU_DIR_UP : IMU_DIR_DOWN;
        return true;
    }
    if (abs_horizontal >= HORIZONTAL_TRIGGER_THRESHOLD &&
        abs_horizontal > abs_z) {
        *direction = horizontal < 0 ? IMU_DIR_LEFT : IMU_DIR_RIGHT;
        return true;
    }
    return false;
}

static bool is_opposite_dir(imu_dir_t a, imu_dir_t b)
{
    return (a == IMU_DIR_LEFT && b == IMU_DIR_RIGHT) ||
           (a == IMU_DIR_RIGHT && b == IMU_DIR_LEFT) ||
           (a == IMU_DIR_UP && b == IMU_DIR_DOWN) ||
           (a == IMU_DIR_DOWN && b == IMU_DIR_UP);
}

static void dispatch_imu_dir(video_poker_t *self, imu_dir_t dir, uint32_t now)
{
    if (dir == IMU_DIR_LEFT) {
        if ((uint32_t)(now - self->last_horz_ms) >= GESTURE_DEDUP_MS) {
            self->last_horz_ms = now;
            handle_move(self, -1);
        }
    } else if (dir == IMU_DIR_RIGHT) {
        if ((uint32_t)(now - self->last_horz_ms) >= GESTURE_DEDUP_MS) {
            self->last_horz_ms = now;
            handle_move(self, 1);
        }
    } else if (dir == IMU_DIR_UP) {
        if ((uint32_t)(now - self->last_up_ms) >= GESTURE_DEDUP_MS) {
            self->last_up_ms = now;
            handle_nod_up(self);
        }
    }
}

static void poll_imu_controls(video_poker_t *self, uint32_t elapsed_ms)
{
    gm_plugin_imu_sample_t imu;
    int32_t gyro_x;
    int32_t gyro_y;
    int32_t gyro_z;
    int32_t abs_x;
    int32_t abs_y;
    int32_t abs_z;
    int32_t horizontal;
    imu_dir_t detected = IMU_DIR_NONE;
    bool valid;
    bool quiet;
    uint32_t now;

    if (self->host->imu_read(&imu) != GM_PLUGIN_OK) return;
    now = self->host->monotonic_ms();
    gyro_x = imu.gyro_raw[0];
    gyro_y = imu.gyro_raw[1];
    gyro_z = imu.gyro_raw[2];
    abs_x = gyro_x < 0 ? -gyro_x : gyro_x;
    abs_y = gyro_y < 0 ? -gyro_y : gyro_y;
    abs_z = gyro_z < 0 ? -gyro_z : gyro_z;
    horizontal = gyro_x - gyro_y;
    valid = classify_imu(gyro_x, gyro_y, gyro_z, &detected);
    quiet = (abs_x < GYRO_RELEASE_THRESHOLD &&
             abs_y < GYRO_RELEASE_THRESHOLD &&
             abs_z < GYRO_RELEASE_THRESHOLD);

    if (!self->imu_armed) {
        /* Allow immediate perpendicular gesture (e.g. turn right then nod up). */
        if (valid && detected != self->last_dir &&
            !is_opposite_dir(detected, self->last_dir)) {
            self->last_dir = detected;
            self->return_seen = false;
            self->rearm_quiet_ms = 0U;
            self->still_no_return_ms = 0U;
            dispatch_imu_dir(self, detected, now);
            return;
        }
        if (!self->return_seen) {
            if ((self->last_dir == IMU_DIR_UP &&
                 gyro_z < -VERTICAL_RETURN_THRESHOLD) ||
                (self->last_dir == IMU_DIR_DOWN &&
                 gyro_z > VERTICAL_RETURN_THRESHOLD) ||
                (self->last_dir == IMU_DIR_LEFT &&
                 horizontal > HORIZONTAL_RETURN_THRESHOLD) ||
                (self->last_dir == IMU_DIR_RIGHT &&
                 horizontal < -HORIZONTAL_RETURN_THRESHOLD)) {
                self->return_seen = true;
                self->rearm_quiet_ms = 0U;
                self->still_no_return_ms = 0U;
                return;
            }
            /* Fallback for simulator or slow return without rebound spike. */
            if (quiet) {
                uint32_t acc = (uint32_t)self->still_no_return_ms + elapsed_ms;
                self->still_no_return_ms = acc > REARM_STILL_FALLBACK_MS
                    ? REARM_STILL_FALLBACK_MS : (uint16_t)acc;
                if (self->still_no_return_ms >= REARM_STILL_FALLBACK_MS) {
                    self->imu_armed = true;
                    self->return_seen = false;
                    self->rearm_quiet_ms = 0U;
                    self->still_no_return_ms = 0U;
                }
            } else {
                self->still_no_return_ms = 0U;
            }
            return;
        }
        if (quiet) {
            uint32_t acc = (uint32_t)self->rearm_quiet_ms + elapsed_ms;
            self->rearm_quiet_ms = acc > REARM_QUIET_MS
                ? REARM_QUIET_MS : (uint16_t)acc;
            if (self->rearm_quiet_ms >= REARM_QUIET_MS) {
                self->imu_armed = true;
                self->return_seen = false;
                self->rearm_quiet_ms = 0U;
                self->still_no_return_ms = 0U;
            }
        } else {
            self->rearm_quiet_ms = 0U;
        }
        return;
    }

    if (!valid) return;
    self->last_dir = detected;
    self->imu_armed = false;
    self->return_seen = false;
    self->rearm_quiet_ms = 0U;
    self->still_no_return_ms = 0U;
    dispatch_imu_dir(self, detected, now);
}

static void reset_exit_hold(video_poker_t *self)
{
    self->holding_exit = false;
    self->exit_hold_ms = 0U;
    if (self->exit_arc != NULL) {
        self->ui->arc_set_value(self->exit_arc, 0);
        self->ui->obj_add_flag(self->exit_arc, GM_PLUGIN_LVGL_FLAG_HIDDEN);
    }
}

static void clear_ui_pointers(video_poker_t *self)
{
    uint8_t i;
    self->root = NULL;
    self->top_bar = NULL;
    self->credits_label = NULL;
    self->hand_label = NULL;
    for (i = 0U; i < VP_HAND_SIZE; ++i) {
        self->hold_badges[i] = NULL;
        self->hold_labels[i] = NULL;
        self->cards[i] = NULL;
        self->card_top_labels[i] = NULL;
        self->card_center_labels[i] = NULL;
        self->card_suit_images[i] = NULL;
        self->card_bottom_labels[i] = NULL;
    }
    self->deal_btn = NULL;
    self->deal_title = NULL;
    self->deal_sub = NULL;
    self->cursor_label = NULL;
    self->help_label = NULL;
    self->exit_arc = NULL;
}

static gm_plugin_result_t create_ui(video_poker_t *self)
{
    gm_plugin_display_info_t display;
    gm_plugin_lvgl_obj_t *host_root = self->ui->root_get();
    gm_plugin_lvgl_style_value_t large_font = {0};
    int16_t usable_w;
    int16_t total_slots_w;
    int16_t play_top;
    int16_t play_bottom;
    int16_t play_h;
    uint8_t i;

    if (host_root == NULL ||
        self->host->display_get_info(&display) != GM_PLUGIN_OK) {
        return GM_PLUGIN_ESTATE;
    }

    self->screen_w = (int16_t)display.width;
    self->screen_h = (int16_t)display.height;
    usable_w = (int16_t)(self->screen_w - SIDE_MARGIN * 2);
    self->slot_w = (int16_t)((usable_w - SLOT_GAP * (int16_t)(VP_SLOT_COUNT - 1U)) /
                             (int16_t)VP_SLOT_COUNT);
    if (self->slot_w < MIN_SLOT_W) return GM_PLUGIN_ENOTSUP;
    if (self->slot_w > 96) self->slot_w = 96;

    total_slots_w = (int16_t)(self->slot_w * (int16_t)VP_SLOT_COUNT +
                              SLOT_GAP * (int16_t)(VP_SLOT_COUNT - 1U));
    self->slots_left = (int16_t)((self->screen_w - total_slots_w) / 2);

    play_top = (int16_t)(TOP_BAR_Y + TOP_BAR_H + HOLD_BADGE_H + HOLD_BADGE_GAP +
                         SELECTED_LIFT_Y + 6);
    play_bottom = (int16_t)(self->screen_h - FOOTER_H - CURSOR_H - 8);
    play_h = (int16_t)(play_bottom - play_top);
    if (play_h < MIN_CARD_H) return GM_PLUGIN_ENOTSUP;
    self->card_h = play_h > 144 ? 144 : play_h;
    self->card_y = (int16_t)(play_top + (play_h - self->card_h) / 2);
    self->deal_h = (int16_t)(self->card_h * 3 / 4);
    if (self->deal_h < 68) self->deal_h = self->card_h;
    self->deal_y = (int16_t)(self->card_y + (self->card_h - self->deal_h) / 2);

    self->ui->obj_clean(host_root);
    clear_ui_pointers(self);

    self->root = self->ui->obj_create(host_root);
    if (self->root == NULL) return GM_PLUGIN_ENOMEM;
    self->ui->obj_set_size(self->root, self->screen_w, self->screen_h);
    self->ui->obj_align(self->root, GM_PLUGIN_LVGL_ALIGN_CENTER, 0, 0);
    style_box(self, self->root, 0x00U, 0x00U, 0U, 0U);

    /* Top UI bar: winnings/credits on left, hand result/type on right */
    self->top_bar = self->ui->obj_create(self->root);
    if (self->top_bar == NULL) return GM_PLUGIN_ENOMEM;
    self->ui->obj_set_pos(self->top_bar, SIDE_MARGIN, TOP_BAR_Y);
    self->ui->obj_set_size(self->top_bar, usable_w, TOP_BAR_H);
    style_box(self, self->top_bar, 0x10U, 0x80U, 1U, 6U);

    self->credits_label = self->ui->label_create(self->top_bar);
    self->hand_label = self->ui->label_create(self->top_bar);
    if (self->credits_label == NULL || self->hand_label == NULL) {
        return GM_PLUGIN_ENOMEM;
    }
    self->ui->obj_align(self->credits_label, GM_PLUGIN_LVGL_ALIGN_LEFT_MID, 10, 0);
    set_style(self, self->credits_label, GM_PLUGIN_LVGL_STYLE_TEXT_COLOR, col(0xFFU));

    self->ui->obj_align(self->hand_label, GM_PLUGIN_LVGL_ALIGN_RIGHT_MID, -10, 0);
    set_style(self, self->hand_label, GM_PLUGIN_LVGL_STYLE_TEXT_COLOR, col(0xFFU));
    set_style(self, self->hand_label, GM_PLUGIN_LVGL_STYLE_TEXT_ALIGN,
              num(GM_PLUGIN_LVGL_TEXT_ALIGN_RIGHT));

    large_font.ptr = self->ui->font_large != NULL
        ? self->ui->font_large : self->ui->font_default;

    /* 5 Playing Cards + HOLD Badges */
    for (i = 0U; i < VP_HAND_SIZE; ++i) {
        int16_t x = slot_x(self, i);

        self->hold_badges[i] = self->ui->obj_create(self->root);
        if (self->hold_badges[i] == NULL) return GM_PLUGIN_ENOMEM;
        self->ui->obj_set_pos(self->hold_badges[i], x,
                              (int16_t)(self->card_y - HOLD_BADGE_H - HOLD_BADGE_GAP));
        self->ui->obj_set_size(self->hold_badges[i], self->slot_w, HOLD_BADGE_H);
        style_box(self, self->hold_badges[i], 0xFFU, 0xFFU, 0U, 4U);
        self->hold_labels[i] = self->ui->label_create(self->hold_badges[i]);
        if (self->hold_labels[i] == NULL) return GM_PLUGIN_ENOMEM;
        self->ui->label_set_text(self->hold_labels[i], "HOLD");
        set_style(self, self->hold_labels[i], GM_PLUGIN_LVGL_STYLE_TEXT_COLOR, col(0x00U));
        self->ui->obj_align(self->hold_labels[i], GM_PLUGIN_LVGL_ALIGN_CENTER, 0, 0);
        self->ui->obj_add_flag(self->hold_badges[i], GM_PLUGIN_LVGL_FLAG_HIDDEN);

        self->cards[i] = self->ui->obj_create(self->root);
        if (self->cards[i] == NULL) return GM_PLUGIN_ENOMEM;
        self->ui->obj_set_pos(self->cards[i], x, self->card_y);
        self->ui->obj_set_size(self->cards[i], self->slot_w, self->card_h);
        style_box(self, self->cards[i], 0x10U, 0x70U, 1U, 6U);

        self->card_top_labels[i] = self->ui->label_create(self->cards[i]);
        self->card_center_labels[i] = self->ui->label_create(self->cards[i]);
        self->card_bottom_labels[i] = self->ui->label_create(self->cards[i]);
        if (self->card_top_labels[i] == NULL ||
            self->card_center_labels[i] == NULL ||
            self->card_bottom_labels[i] == NULL) {
            return GM_PLUGIN_ENOMEM;
        }

        self->ui->obj_align(self->card_top_labels[i],
                            GM_PLUGIN_LVGL_ALIGN_TOP_LEFT, 6, 4);
        set_style(self, self->card_top_labels[i],
                  GM_PLUGIN_LVGL_STYLE_TEXT_COLOR, col(0xFFU));

        self->ui->obj_align(self->card_center_labels[i],
                            GM_PLUGIN_LVGL_ALIGN_CENTER, 0, 0);
        set_style(self, self->card_center_labels[i],
                  GM_PLUGIN_LVGL_STYLE_TEXT_FONT, large_font);
        set_style(self, self->card_center_labels[i],
                  GM_PLUGIN_LVGL_STYLE_TEXT_COLOR, col(0xFFU));

        self->ui->obj_align(self->card_bottom_labels[i],
                            GM_PLUGIN_LVGL_ALIGN_BOTTOM_RIGHT, -6, -4);
        set_style(self, self->card_bottom_labels[i],
                  GM_PLUGIN_LVGL_STYLE_TEXT_COLOR, col(0xD0U));

        if (self->has_lvgl_images) {
            gm_plugin_lvgl_image_dsc_t dsc = {0};
            dsc.struct_size = sizeof(dsc);
            dsc.width = VP_SUIT_ICON_W;
            dsc.height = VP_SUIT_ICON_H;
            dsc.format = GM_PLUGIN_LVGL_IMAGE_INDEXED_4BIT;
            dsc.data = vp_suit_spade;
            dsc.data_size = VP_SUIT_ICON_BYTES;
            self->card_suit_images[i] = self->ui->image_create(self->cards[i], &dsc);
            if (self->card_suit_images[i] == NULL) return GM_PLUGIN_ENOMEM;
            self->ui->obj_align(self->card_suit_images[i],
                                GM_PLUGIN_LVGL_ALIGN_CENTER, 0, 0);
            self->ui->obj_add_flag(self->card_suit_images[i],
                                   GM_PLUGIN_LVGL_FLAG_HIDDEN);
        }
    }

    /* DEAL button (slot 5, rightmost) */
    self->deal_btn = self->ui->obj_create(self->root);
    if (self->deal_btn == NULL) return GM_PLUGIN_ENOMEM;
    self->ui->obj_set_pos(self->deal_btn, slot_x(self, VP_SLOT_DEAL), self->deal_y);
    self->ui->obj_set_size(self->deal_btn, self->slot_w, self->deal_h);
    style_box(self, self->deal_btn, 0x20U, 0x90U, 2U, 8U);

    self->deal_title = self->ui->label_create(self->deal_btn);
    self->deal_sub = self->ui->label_create(self->deal_btn);
    if (self->deal_title == NULL || self->deal_sub == NULL) {
        return GM_PLUGIN_ENOMEM;
    }
    self->ui->label_set_text(self->deal_title, "DEAL");
    set_style(self, self->deal_title, GM_PLUGIN_LVGL_STYLE_TEXT_COLOR, col(0xFFU));
    self->ui->obj_align(self->deal_title, GM_PLUGIN_LVGL_ALIGN_CENTER, 0, -10);

    self->ui->label_set_text(self->deal_sub, "NEW");
    set_style(self, self->deal_sub, GM_PLUGIN_LVGL_STYLE_TEXT_COLOR, col(0xB0U));
    self->ui->obj_align(self->deal_sub, GM_PLUGIN_LVGL_ALIGN_CENTER, 0, 14);

    /* Selection arrow below active slot */
    self->cursor_label = self->ui->label_create(self->root);
    if (self->cursor_label == NULL) return GM_PLUGIN_ENOMEM;
    self->ui->obj_set_size(self->cursor_label, self->slot_w, CURSOR_H);
    self->ui->label_set_text(self->cursor_label, "^");
    set_style(self, self->cursor_label, GM_PLUGIN_LVGL_STYLE_TEXT_COLOR, col(0xFFU));
    set_style(self, self->cursor_label, GM_PLUGIN_LVGL_STYLE_TEXT_ALIGN,
              num(GM_PLUGIN_LVGL_TEXT_ALIGN_CENTER));

    /* Bottom controls hint */
    self->help_label = self->ui->label_create(self->root);
    if (self->help_label == NULL) return GM_PLUGIN_ENOMEM;
    self->ui->obj_set_size(self->help_label, usable_w, FOOTER_H);
    self->ui->label_set_long_mode(self->help_label, GM_PLUGIN_LVGL_LABEL_CLIP);
    self->ui->label_set_text(self->help_label,
                             "L/R: SELECT  NOD UP: HOLD/DEAL  HOLD: EXIT");
    set_style(self, self->help_label, GM_PLUGIN_LVGL_STYLE_TEXT_COLOR, col(0x88U));
    set_style(self, self->help_label, GM_PLUGIN_LVGL_STYLE_TEXT_ALIGN,
              num(GM_PLUGIN_LVGL_TEXT_ALIGN_CENTER));
    self->ui->obj_align(self->help_label, GM_PLUGIN_LVGL_ALIGN_BOTTOM_MID, 0, -4);

    /* Long-press exit progress arc */
    self->exit_arc = self->ui->arc_create(self->root);
    if (self->exit_arc == NULL) return GM_PLUGIN_ENOMEM;
    self->ui->obj_set_size(self->exit_arc, 72, 72);
    self->ui->obj_align(self->exit_arc, GM_PLUGIN_LVGL_ALIGN_CENTER, 0, 0);
    self->ui->arc_set_range(self->exit_arc, 0, 100);
    self->ui->arc_set_value(self->exit_arc, 0);
    self->ui->obj_add_flag(self->exit_arc, GM_PLUGIN_LVGL_FLAG_HIDDEN);

    return GM_PLUGIN_OK;
}

static gm_plugin_result_t plugin_start(void *opaque)
{
    video_poker_t *self = opaque;
    gm_plugin_result_t result;
    gm_plugin_imu_modes_t imu_modes = GM_PLUGIN_IMU_ENABLE_RAW;

    result = example_call_ui_start(&s_call_ui);
    if (result != GM_PLUGIN_OK) return result;

    if (self->has_imu_events) {
        imu_modes |= GM_PLUGIN_IMU_ENABLE_GESTURES;
    }
    result = self->host->imu_enable(imu_modes);
    if (result != GM_PLUGIN_OK) {
        example_call_ui_stop(&s_call_ui);
        return result;
    }

    result = create_ui(self);
    if (result != GM_PLUGIN_OK) {
        (void)self->host->imu_enable(GM_PLUGIN_IMU_ENABLE_NONE);
        if (self->ui->root_get() != NULL) {
            self->ui->obj_clean(self->ui->root_get());
        }
        clear_ui_pointers(self);
        example_call_ui_stop(&s_call_ui);
        return result;
    }

    vp_init(&self->poker, gather_entropy(self));
    reset_imu_recognizer(self);
    reset_exit_hold(self);
    self->last_horz_ms = 0U;
    self->last_up_ms = 0U;
    render_all(self);
    return GM_PLUGIN_OK;
}

static void plugin_resume(void *opaque)
{
    video_poker_t *self = opaque;
    reset_imu_recognizer(self);
    reset_exit_hold(self);
}

static void plugin_suspend(void *opaque)
{
    video_poker_t *self = opaque;
    reset_imu_recognizer(self);
    reset_exit_hold(self);
}

static void plugin_loop(void *opaque, uint32_t elapsed_ms)
{
    video_poker_t *self = opaque;
    if (elapsed_ms > 150U) elapsed_ms = 150U;

    if (self->holding_exit) {
        self->exit_hold_ms += elapsed_ms;
        if (self->exit_hold_ms >= EXIT_HOLD_MS) {
            reset_exit_hold(self);
            self->host->app_exit();
            return;
        }
        if (self->exit_arc != NULL) {
            int16_t pct = (int16_t)(self->exit_hold_ms * 100U / EXIT_HOLD_MS);
            self->ui->arc_set_value(self->exit_arc, pct);
        }
    }

    self->frame_accumulator += elapsed_ms;
    if (self->frame_accumulator >= FRAME_MS) {
        uint32_t step = self->frame_accumulator;
        self->frame_accumulator = 0U;
        poll_imu_controls(self, step);
    }
}

static bool plugin_event(void *opaque, const gm_plugin_event_t *event)
{
    video_poker_t *self = opaque;
    uint32_t now;
    if (event == NULL) return false;
    now = self->host->monotonic_ms();

    if (event->type == GM_PLUGIN_EVENT_IMU_GESTURE) {
        if (!event->data.imu_gesture.active) return true;
        switch (event->data.imu_gesture.gesture) {
        case GM_PLUGIN_IMU_GESTURE_LEFT:
            dispatch_imu_dir(self, IMU_DIR_LEFT, now);
            return true;
        case GM_PLUGIN_IMU_GESTURE_RIGHT:
            dispatch_imu_dir(self, IMU_DIR_RIGHT, now);
            return true;
        case GM_PLUGIN_IMU_GESTURE_HEAD_RAISE:
            dispatch_imu_dir(self, IMU_DIR_UP, now);
            return true;
        default:
            return false;
        }
    }

    if (event->type == GM_PLUGIN_EVENT_BUTTON) {
        gm_plugin_button_t button = event->data.button.button;
        gm_plugin_button_action_t action = event->data.button.action;

        if (button == GM_PLUGIN_BUTTON_PRIMARY) {
            if (action == GM_PLUGIN_BUTTON_ACTION_LONG ||
                action == GM_PLUGIN_BUTTON_ACTION_VERY_LONG) {
                self->holding_exit = true;
                self->exit_hold_ms = 0U;
                if (self->exit_arc != NULL) {
                    self->ui->arc_set_value(self->exit_arc, 0);
                    self->ui->obj_clear_flag(self->exit_arc,
                                             GM_PLUGIN_LVGL_FLAG_HIDDEN);
                }
                return true;
            }
            if (action == GM_PLUGIN_BUTTON_ACTION_RELEASE) {
                reset_exit_hold(self);
                return true;
            }
            if (action == GM_PLUGIN_BUTTON_ACTION_SINGLE) {
                handle_nod_up(self);
                return true;
            }
            return false;
        }

        if (action == GM_PLUGIN_BUTTON_ACTION_TRIGGER) {
            if (button == GM_PLUGIN_BUTTON_LEFT) {
                handle_move(self, -1);
                return true;
            }
            if (button == GM_PLUGIN_BUTTON_RIGHT) {
                handle_move(self, 1);
                return true;
            }
            if (button == GM_PLUGIN_BUTTON_UP) {
                handle_nod_up(self);
                return true;
            }
            if (button == GM_PLUGIN_BUTTON_BACK) {
                self->host->app_exit();
                return true;
            }
        }
    }

    return false;
}

static void plugin_stop(void *opaque)
{
    video_poker_t *self = opaque;
    example_call_ui_stop(&s_call_ui);
    (void)self->host->imu_enable(GM_PLUGIN_IMU_ENABLE_NONE);
    if (self->ui->root_get() != NULL) {
        self->ui->obj_clean(self->ui->root_get());
    }
    clear_ui_pointers(self);
    reset_imu_recognizer(self);
    reset_exit_hold(self);
}

gm_plugin_result_t gm_plugin_entry(const gm_plugin_host_api_t *host,
                                   gm_plugin_descriptor_t *plugin)
{
    const gm_plugin_capabilities_t required =
        GM_PLUGIN_CAP_IMU_RAW | GM_PLUGIN_CAP_BUTTON;
    const void *ext = NULL;

    if (host == NULL || plugin == NULL ||
        host->struct_size < GM_PLUGIN_HOST_API_MIN_SIZE ||
        !GM_PLUGIN_VERSION_COMPATIBLE(host->abi_version,
                                      GM_PLUGIN_ABI_MIN_VERSION) ||
        plugin->struct_size < GM_PLUGIN_DESCRIPTOR_MIN_SIZE ||
        host->display_get_info == NULL ||
        host->monotonic_ms == NULL ||
        host->imu_enable == NULL ||
        host->imu_read == NULL ||
        host->app_exit == NULL ||
        host->graphics.lvgl == NULL ||
        (host->capabilities & required) != required) {
        return GM_PLUGIN_ENOTSUP;
    }

    game.host = host;
    game.ui = host->graphics.lvgl;
    if (game.ui->struct_size < GM_PLUGIN_LVGL_API_MIN_SIZE ||
        !GM_PLUGIN_VERSION_COMPATIBLE(game.ui->api_version,
                                      GM_PLUGIN_LVGL_API_MIN_VERSION)) {
        return GM_PLUGIN_EVERSION;
    }

    if (gm_plugin_libc_get(host, &game.libc) != GM_PLUGIN_OK) {
        return GM_PLUGIN_ENOTSUP;
    }

    game.random_api = NULL;
    if (host->extension_get != NULL &&
        host->extension_get(GM_PLUGIN_EXTENSION_RANDOM, &ext) == GM_PLUGIN_OK &&
        ext != NULL) {
        game.random_api = (const gm_plugin_random_extension_api_t *)ext;
    }

    game.has_lvgl_images =
        GM_PLUGIN_VERSION_COMPATIBLE(game.ui->api_version,
                                     GM_PLUGIN_VERSION(1U, 1U)) &&
        game.ui->struct_size >= GM_PLUGIN_LVGL_API_1_1_SIZE &&
        game.ui->image_create != NULL &&
        game.ui->image_set_source != NULL;

    game.has_imu_events =
        (host->capabilities & GM_PLUGIN_CAP_IMU_EVENTS) != 0U;

    s_call_ui.host = host;
    plugin->abi_version = GM_PLUGIN_ABI_MIN_VERSION;
    plugin->context = &game;
    plugin->on_start = plugin_start;
    plugin->on_resume = plugin_resume;
    plugin->on_loop = plugin_loop;
    plugin->on_event = plugin_event;
    plugin->on_suspend = plugin_suspend;
    plugin->on_stop = plugin_stop;
    return GM_PLUGIN_OK;
}

#include <stdio.h>
#include <string.h>
#include <math.h>
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "hardware/clocks.h"
#include "hardware/flash.h"
#include "ui_menu.h"
#include "button.h"
#include "gfx.h"
#include "st7735s.h"
#include "lfs_pico.h"
#include "littlefs/lfs.h"
#include <stdlib.h>
#include "upng.h"

// ---------------------------------------------------------------------------
// Forward declarations (list_item_func 시그니처)
// ---------------------------------------------------------------------------
static widget_act wnd_lcd_test(uint16_t *buf, uint8_t* ctx, bool first_call);
static widget_act wnd_display_id(uint16_t *buf, uint8_t* ctx, bool first_call);
static widget_act wnd_display_time(uint16_t *buf, uint8_t* ctx, bool first_call);
static widget_act wnd_display_color(uint16_t *buf, uint8_t* ctx, bool first_call);
static widget_act wnd_display_pattern(uint16_t *buf, uint8_t* ctx, bool first_call);
static widget_act wnd_display_progress(uint16_t *buf, uint8_t* ctx, bool first_call);
static widget_act wnd_display_text(uint16_t *buf, uint8_t* ctx, bool first_call);
static widget_act wnd_display_menu(uint16_t *buf, uint8_t* ctx, bool first_call);
static widget_act wnd_display_button(uint16_t *buf, uint8_t* ctx, bool first_call);
static widget_act wnd_menu_file_selector(uint16_t *buf, uint8_t* ctx, bool first_call);


// ---------------------------------------------------------------------------
// 시간 포맷 헬퍼 (부팅 후 경과 시간 기반 시:분:초)
// ---------------------------------------------------------------------------
static void get_formatted_time(char *out_str, size_t max_len) {
    uint32_t total_sec = to_ms_since_boot(get_absolute_time()) / 1000;
    uint32_t hours = (total_sec / 3600) % 24;
    uint32_t minutes = (total_sec / 60) % 60;
    uint32_t seconds = total_sec % 60;
    snprintf(out_str, max_len, "%02lu:%02lu:%02lu", (unsigned long)hours, (unsigned long)minutes, (unsigned long)seconds);
}

// ---------------------------------------------------------------------------
// 공통 UI 요소 렌더러
// ---------------------------------------------------------------------------
static void render_header(uint16_t *buf, const char *title) {
    // Title Bar 배경 (어두운 파랑)
    gfx_fill_rect(buf, 0, 0, LCD_WIDTH, 14, COLOR_NAVY);
    gfx_draw_fast_h_line(buf, 0, 14, LCD_WIDTH, COLOR_CYAN);

    // Title 텍스트
    gfx_draw_string(buf, 3, 3, title, COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);

    // 시각 텍스트 (우측 정렬)
    char time_str[16];
    get_formatted_time(time_str, sizeof(time_str));
    gfx_draw_string(buf, LCD_WIDTH - (8 * 8) - 2, 3, time_str, COLOR_YELLOW, GFX_COLOR_TRANSPARENT, 1);
}

static void render_footer(uint16_t *buf, const char *left_hint, const char *right_hint) {
    int footer_y = LCD_HEIGHT - 14;
    // Status Bar 배경 (짙은 회색)
    gfx_fill_rect(buf, 0, footer_y, LCD_WIDTH, 14, COLOR_DARKGRAY);
    gfx_draw_fast_h_line(buf, 0, footer_y - 1, LCD_WIDTH, COLOR_LIGHTGRAY);

    if (left_hint) {
        gfx_draw_string(buf, 3, footer_y + 3, left_hint, COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);
    }
    if (right_hint) {
        int len = (int)strlen(right_hint);
        int x = LCD_WIDTH - (len * 8) - 2;
        gfx_draw_string(buf, x, footer_y + 3, right_hint, COLOR_CYAN, GFX_COLOR_TRANSPARENT, 1);
    }
}

// ---------------------------------------------------------------------------
// 메뉴 리스트 렌더링 (menu_ctx 기반)
// ---------------------------------------------------------------------------
static void render_menu_list(uint16_t *buf, list_widget* p_list, int selected, int scroll_top) {

    // 1. Title Bar
    render_header(buf, p_list->title);

    // 2. Body: 메뉴 항목 표시 (반응형 행 높이)
    int start_y = 16;
    int footer_y = LCD_HEIGHT - 14;
    int available_h = footer_y - start_y;
    int item_height = available_h / MENU_VISIBLE_COUNT;

    for (int i = 0; i < MENU_VISIBLE_COUNT; i++) {
        int item_idx = scroll_top + i;
        if (item_idx >= p_list->num_items) break;

        int y = start_y + (i * item_height);
        bool is_selected = (item_idx == selected);

        if (is_selected) {
            // 현재 선택된 메뉴는 역상(Inverted) 하이라이트 표시
            gfx_fill_rect(buf, 2, y + 1, LCD_WIDTH - 10, item_height - 2, COLOR_WHITE);
            
            // 번호와 메뉴명 출력 (검은색 폰트)
            char text[32];
            snprintf(text, sizeof(text), "%-11s", p_list->item[item_idx]);
            gfx_draw_string(buf, 4, y + (item_height - 8) / 2, text, COLOR_BLACK, GFX_COLOR_TRANSPARENT, 1);
        } else {
            // 미선택 메뉴는 일반 텍스트
            gfx_fill_rect(buf, 2, y + 1, LCD_WIDTH - 10, item_height - 2, COLOR_BLACK);
            char text[32];
            snprintf(text, sizeof(text), "%-11s", p_list->item[item_idx]);
            gfx_draw_string(buf, 4, y + (item_height - 8) / 2, text, COLOR_LIGHTGRAY, GFX_COLOR_TRANSPARENT, 1);
        }
    }

    // 3. 우측 스크롤 바 인디케이터
    int track_x = LCD_WIDTH - 6;
    int track_y = start_y;
    int track_h = item_height * MENU_VISIBLE_COUNT;
    gfx_fill_rect(buf, track_x, track_y, 4, track_h, COLOR_DARKGRAY);

    
    // 스크롤 썸(Thumb) 계산
    int thumb_h = (track_h * MENU_VISIBLE_COUNT) / p_list->num_items;
    int max_scroll = p_list->num_items - MENU_VISIBLE_COUNT;
    int thumb_y = track_y;
    if (max_scroll > 0) {
        thumb_y += (scroll_top * (track_h - thumb_h)) / max_scroll;
    }
    gfx_fill_rect(buf, track_x, thumb_y, 4, thumb_h, COLOR_CYAN);

    // 4. Status Bar (하단 인디케이터 및 버튼 가이드)
    char status_str[32];
    snprintf(status_str, sizeof(status_str), "[%02d/%02d]", selected + 1, p_list->num_items);
    render_footer(buf, status_str, "OK:Enter");
}

// ---------------------------------------------------------------------------
// 각 서브 화면 렌더링 함수들 (list_item_func 시그니처)
// ---------------------------------------------------------------------------

// 1) LCD Test: 테두리, 대각선, 십자선, 체커보드, 컬러박스
static widget_act wnd_lcd_test(uint16_t *buf, uint8_t* ctx, bool first_call) {
    if(first_call) {
        gfx_clear(buf, COLOR_BLACK);
        render_header(buf, "LCD TEST");

        int body_top = 18;
        int body_bottom = LCD_HEIGHT - 18;
        int body_h = body_bottom - body_top;

        // 화면 영역 테두리
        gfx_draw_rect(buf, 2, body_top, LCD_WIDTH - 4, body_h, COLOR_WHITE);
        gfx_draw_rect(buf, 4, body_top + 2, LCD_WIDTH - 8, body_h - 4, COLOR_RED);

        // 십자선
        gfx_draw_line(buf, LCD_WIDTH / 2, body_top + 2, LCD_WIDTH / 2, body_bottom - 2, COLOR_GREEN);
        gfx_draw_line(buf, 4, (body_top + body_bottom) / 2, LCD_WIDTH - 5, (body_top + body_bottom) / 2, COLOR_GREEN);

        // 대각선
        gfx_draw_line(buf, 4, body_top + 2, LCD_WIDTH - 5, body_bottom - 2, COLOR_DARKGRAY);
        gfx_draw_line(buf, 4, body_bottom - 2, LCD_WIDTH - 5, body_top + 2, COLOR_DARKGRAY);

        // 컬러 블록
        int block_w = (LCD_WIDTH >= 240) ? 40 : 20;
        int block_h = (LCD_HEIGHT >= 320) ? 25 : 15;
        int block_y = body_top + 10;
        int block_spacing = (LCD_WIDTH - 20) / 4;
        gfx_fill_rect(buf, 10 + 0 * block_spacing, block_y, block_w, block_h, COLOR_RED);
        gfx_fill_rect(buf, 10 + 1 * block_spacing, block_y, block_w, block_h, COLOR_GREEN);
        gfx_fill_rect(buf, 10 + 2 * block_spacing, block_y, block_w, block_h, COLOR_BLUE);
        gfx_fill_rect(buf, 10 + 3 * block_spacing, block_y, block_w, block_h, COLOR_YELLOW);

        // 미니 체커보드
        int checker_y_start = body_bottom - 35;
        int checker_x_start = LCD_WIDTH / 2 - 40;
        for (int y = checker_y_start; y < checker_y_start + 25; y += 5) {
            for (int x = checker_x_start; x < checker_x_start + 80; x += 5) {
                if (((x / 5) + (y / 5)) % 2 == 0) {
                    gfx_fill_rect(buf, x, y, 5, 5, COLOR_CYAN);
                }
            }
        }

        render_footer(buf, "Pattern OK", "[CANCEL]");
    }

    // CANCEL로 상위 메뉴 복귀
    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }
    return WG_NONE;
}

// 2) Display ID: 고유 보드 ID, 클럭, 패널 정보
static widget_act wnd_display_id(uint16_t *buf, uint8_t* ctx, bool first_call) {
    if(first_call) {
        gfx_clear(buf, COLOR_BLACK);
        render_header(buf, "DEVICE ID");

        char board_id_str[33] = "Unknown";
        pico_get_unique_board_id_string(board_id_str, sizeof(board_id_str));

        uint32_t sys_khz = clock_get_hz(clk_sys) / 1000;

        gfx_draw_string(buf, 4, 20, "MCU: RP2040", COLOR_CYAN, GFX_COLOR_TRANSPARENT, 1);
        
        char clk_buf[24];
        snprintf(clk_buf, sizeof(clk_buf), "Clock:%luMHz", (unsigned long)(sys_khz / 1000));
        gfx_draw_string(buf, 4, 34, clk_buf, COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);

        gfx_draw_string(buf, 4, 48, "Board ID:", COLOR_YELLOW, GFX_COLOR_TRANSPARENT, 1);
        // 16글자 ID를 8자씩 2줄로 표시
        char id_part1[9] = {0};
        char id_part2[9] = {0};
        strncpy(id_part1, board_id_str, 8);
        if (strlen(board_id_str) >= 8) {
            strncpy(id_part2, board_id_str + 8, 8);
        }
        gfx_draw_string(buf, 12, 60, id_part1, COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);
        gfx_draw_string(buf, 12, 72, id_part2, COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);

        char lcd_info[24];
        snprintf(lcd_info, sizeof(lcd_info), "LCD: %s", LCD_NAME);
        gfx_draw_string(buf, 4, 88, lcd_info, COLOR_GREEN, GFX_COLOR_TRANSPARENT, 1);

        uint8_t unique_id[8];
        flash_get_unique_id(unique_id);    

        char flash_buf[24];
        snprintf(flash_buf, sizeof(flash_buf), "F ID:%02X%02X_%02X%02X", 
                unique_id[0], unique_id[1], unique_id[2], unique_id[3]);

        gfx_draw_string(buf, 4, 100, flash_buf, COLOR_MAGENTA, GFX_COLOR_TRANSPARENT, 1);

        render_footer(buf, "Info Ready", "[CANCEL]");
    }

    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }
    return WG_NONE;
}

// 3) Display Time: 대형 디지털 시계 및 아날로그 시계 애니메이션
static widget_act wnd_display_time(uint16_t *buf, uint8_t* ctx, bool first_call) {
    gfx_clear(buf, COLOR_BLACK);
    render_header(buf, "TIME DISP");

    uint32_t now_ms = to_ms_since_boot(get_absolute_time());
    uint32_t total_sec = now_ms / 1000;
    uint32_t hours = (total_sec / 3600) % 24;
    uint32_t minutes = (total_sec / 60) % 60;
    uint32_t seconds = total_sec % 60;
    uint32_t sub_sec = (now_ms % 1000) / 100;

    // 디지털 시계 텍스트 (Size 2)
    char time_buf[16];
    snprintf(time_buf, sizeof(time_buf), "%02lu:%02lu", (unsigned long)hours, (unsigned long)minutes);
    gfx_draw_string(buf, 18, 22, time_buf, COLOR_YELLOW, GFX_COLOR_TRANSPARENT, 2);

    char sec_buf[16];
    snprintf(sec_buf, sizeof(sec_buf), ":%02lu.%lu", (unsigned long)seconds, (unsigned long)sub_sec);
    gfx_draw_string(buf, 98, 26, sec_buf, COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);

    // 아날로그 원형 시계
    int center_x = 64;
    int center_y = 75;
    int radius = 28;
    gfx_draw_circle(buf, center_x, center_y, radius, COLOR_CYAN);
    gfx_draw_circle(buf, center_x, center_y, radius - 1, COLOR_DARKBLUE);
    gfx_fill_circle(buf, center_x, center_y, 2, COLOR_WHITE);

    // 12, 3, 6, 9 눈금
    gfx_draw_pixel(buf, center_x, center_y - radius + 2, COLOR_WHITE);
    gfx_draw_pixel(buf, center_x, center_y + radius - 2, COLOR_WHITE);
    gfx_draw_pixel(buf, center_x - radius + 2, center_y, COLOR_WHITE);
    gfx_draw_pixel(buf, center_x + radius - 2, center_y, COLOR_WHITE);

    // 초침 (Sec hand)
    float sec_angle = (seconds * 6.0f + (now_ms % 1000) * 0.006f) * 3.14159f / 180.0f - 1.5708f;
    int sec_x = center_x + (int)(cosf(sec_angle) * (radius - 4));
    int sec_y = center_y + (int)(sinf(sec_angle) * (radius - 4));
    gfx_draw_line(buf, center_x, center_y, sec_x, sec_y, COLOR_RED);

    // 분침 (Min hand)
    float min_angle = (minutes * 6.0f + seconds * 0.1f) * 3.14159f / 180.0f - 1.5708f;
    int min_x = center_x + (int)(cosf(min_angle) * (radius - 8));
    int min_y = center_y + (int)(sinf(min_angle) * (radius - 8));
    gfx_draw_line(buf, center_x, center_y, min_x, min_y, COLOR_GREEN);

    // 시침 (Hour hand)
    float hour_angle = ((hours % 12) * 30.0f + minutes * 0.5f) * 3.14159f / 180.0f - 1.5708f;
    int hour_x = center_x + (int)(cosf(hour_angle) * (radius - 14));
    int hour_y = center_y + (int)(sinf(hour_angle) * (radius - 14));
    gfx_draw_line(buf, center_x, center_y, hour_x, hour_y, COLOR_WHITE);

    render_footer(buf, "Clock Running", "[CANCEL]");

    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }
    return WG_NONE;
}

// 4) Display Color: 팔레트 및 그라디언트 바
static widget_act wnd_display_color(uint16_t *buf, uint8_t* ctx, bool first_call) {
    if(first_call) {
        gfx_clear(buf, COLOR_BLACK);
        render_header(buf, "COLOR PAL");

        static const struct {
            uint16_t color;
            const char *name;
        } palette[] = {
            {COLOR_RED,     "RED"},
            {COLOR_GREEN,   "GREEN"},
            {COLOR_BLUE,    "BLUE"},
            {COLOR_YELLOW,  "YELLOW"},
            {COLOR_CYAN,    "CYAN"},
            {COLOR_MAGENTA, "MAGEN"},
            {COLOR_ORANGE,  "ORANG"},
            {COLOR_WHITE,   "WHITE"}
        };

        // 8개 색상 블록
        for (int i = 0; i < 8; i++) {
            int x = 4 + (i % 4) * 30;
            int y = 20 + (i / 4) * 26;
            gfx_fill_rect(buf, x, y, 28, 14, palette[i].color);
            gfx_draw_rect(buf, x, y, 28, 14, COLOR_LIGHTGRAY);
            gfx_draw_string(buf, x + 2, y + 16, palette[i].name, COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);
        }

        // 그라디언트 바 3종 (R, G, B)
        gfx_draw_string(buf, 4, 76, "Gradients:", COLOR_LIGHTGRAY, GFX_COLOR_TRANSPARENT, 1);
        for (int x = 0; x < 120; x++) {
            uint8_t val5 = (x * 31) / 119;
            uint8_t val6 = (x * 63) / 119;

            uint16_t r_col = (val5 << 11);
            uint16_t g_col = (val6 << 5);
            uint16_t b_col = val5;

            gfx_draw_fast_v_line(buf, 4 + x, 88, 6, r_col);
            gfx_draw_fast_v_line(buf, 4 + x, 96, 6, g_col);
            gfx_draw_fast_v_line(buf, 4 + x, 104, 6, b_col);
        }

        render_footer(buf, "RGB565 16-Bit", "[CANCEL]");
    }

    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }
    return WG_NONE;
}

// 5) Display Pattern: 기하학적 도형 및 동심원 패턴
static widget_act wnd_display_pattern(uint16_t *buf, uint8_t* ctx, bool first_call) {
    struct {
        float anim_angle;
    } * my_ctx = (void*)ctx;

    if(first_call)
    {
        my_ctx->anim_angle = 0.0f;
    }

    gfx_clear(buf, COLOR_BLACK);
    render_header(buf, "PATTERNS");

    int center_x = 64;
    int center_y = 64;

    // 회전하는 방사형 선 패턴
    my_ctx->anim_angle += 0.05f;
    if (my_ctx->anim_angle > 6.28f) my_ctx->anim_angle = 0.0f;

    for (int i = 0; i < 12; i++) {
        float angle = my_ctx->anim_angle + (i * (6.28318f / 12.0f));
        int px = center_x + (int)(cosf(angle) * 44);
        int py = center_y + (int)(sinf(angle) * 44);
        uint16_t line_col = (i % 2 == 0) ? COLOR_CYAN : COLOR_MAGENTA;
        gfx_draw_line(buf, center_x, center_y, px, py, line_col);
    }

    // 동심원들
    for (int r = 10; r <= 42; r += 10) {
        gfx_draw_circle(buf, center_x, center_y, r, COLOR_YELLOW);
    }

    // 사각 프레임
    gfx_draw_rect(buf, 20, 20, 88, 88, COLOR_WHITE);
    gfx_draw_rect(buf, 35, 35, 58, 58, COLOR_GREEN);

    render_footer(buf, "Geometric", "[CANCEL]");

    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }
    return WG_NONE;
}

// 6) Display Progress: 게이지 바 및 회전 스피너
static widget_act wnd_display_progress(uint16_t *buf, uint8_t* ctx, bool first_call) {

    struct {
        float progress_val;
    } * my_ctx = (void*)ctx;

    if(first_call)
    {
        my_ctx->progress_val = 0.0f;
    }

    gfx_clear(buf, COLOR_BLACK);
    render_header(buf, "PROGRESS");

    // 프로그레스 증가
    my_ctx->progress_val += 1.2f;
    if (my_ctx->progress_val > 100.0f) my_ctx->progress_val = 0.0f;

    int p = (int)my_ctx->progress_val;

    // 상단 텍스트
    char p_str[32];
    snprintf(p_str, sizeof(p_str), "Loading... %3d%%", p);
    gfx_draw_string(buf, 6, 22, p_str, COLOR_YELLOW, GFX_COLOR_TRANSPARENT, 1);

    // 1. 연속 프로그레스 바 (Linear bar)
    gfx_draw_rect(buf, 6, 36, 116, 14, COLOR_WHITE);
    int bar_fill_w = (p * 112) / 100;
    if (bar_fill_w > 0) {
        gfx_fill_rect(buf, 8, 38, bar_fill_w, 10, COLOR_GREEN);
    }

    // 2. 세그먼트 프로그레스 바
    gfx_draw_string(buf, 6, 56, "Block Segments:", COLOR_LIGHTGRAY, GFX_COLOR_TRANSPARENT, 1);
    for (int s = 0; s < 10; s++) {
        int x = 6 + (s * 12);
        gfx_draw_rect(buf, x, 70, 10, 10, COLOR_DARKGRAY);
        if (p >= (s + 1) * 10) {
            gfx_fill_rect(buf, x + 2, 72, 6, 6, COLOR_CYAN);
        }
    }

    // 3. 회전 스피너 (Spinner)
    int sp_cx = 64;
    int sp_cy = 98;
    int sp_r = 10;
    float sp_angle = (my_ctx->progress_val * 3.6f) * 3.14159f / 180.0f;
    int sp_x = sp_cx + (int)(cosf(sp_angle) * sp_r);
    int sp_y = sp_cy + (int)(sinf(sp_angle) * sp_r);

    gfx_draw_circle(buf, sp_cx, sp_cy, sp_r, COLOR_DARKBLUE);
    gfx_fill_circle(buf, sp_x, sp_y, 3, COLOR_ORANGE);

    render_footer(buf, "Auto Running", "[CANCEL]");

    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }
    return WG_NONE;
}

// 7) Display Text: 다양한 크기 및 색상 텍스트 데모
static widget_act wnd_display_text(uint16_t *buf, uint8_t* ctx, bool first_call) {
    if(first_call) {
        gfx_clear(buf, COLOR_BLACK);
        render_header(buf, "TEXT DEMO");

        gfx_draw_string(buf, 4, 18, "ST7735S 1.44\"", COLOR_CYAN, GFX_COLOR_TRANSPARENT, 1);
        gfx_draw_string(buf, 4, 30, "Font: 8x8 ASCII", COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);

        // 2x 스케일 폰트
        gfx_draw_string(buf, 4, 44, "SIZE 2X", COLOR_YELLOW, GFX_COLOR_TRANSPARENT, 2);

        gfx_draw_string(buf, 4, 66, "Red Green Blue", COLOR_MAGENTA, GFX_COLOR_TRANSPARENT, 1);
        
        // 반전 텍스트 박스
        gfx_fill_rect(buf, 4, 80, 120, 14, COLOR_WHITE);
        gfx_draw_string(buf, 8, 83, "INVERTED TEXT", COLOR_BLACK, GFX_COLOR_TRANSPARENT, 1);

        gfx_draw_string(buf, 4, 98, "Line 1234567890", COLOR_GREEN, GFX_COLOR_TRANSPARENT, 1);

        render_footer(buf, "Scale & Color", "[CANCEL]");
    }

    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }
    return WG_NONE;
}

// 8) Display Menu: 계층형 서브메뉴 예시
static widget_act wnd_display_menu(uint16_t *buf, uint8_t* ctx, bool first_call) {
    gfx_clear(buf, COLOR_BLACK);
    render_header(buf, "SUB MENU");

    struct {
        int sub_menu_selected;
    }* my_ctx = (void*)ctx;

    if (first_call) {
        my_ctx->sub_menu_selected = 0;
    }

    // 서브메뉴 내에서의 UP / DOWN
    if (button_was_pressed(BTN_UP)) {
        if (my_ctx->sub_menu_selected > 0) my_ctx->sub_menu_selected--;
        else my_ctx->sub_menu_selected = 3;
    }
    if (button_was_pressed(BTN_DOWN)) {
        if (my_ctx->sub_menu_selected < 3) my_ctx->sub_menu_selected++;
        else my_ctx->sub_menu_selected = 0;
    }

    const char *sub_items[] = {
        "Sub Setting 1",
        "Sub Setting 2",
        "Sub Setting 3",
        "Sub Setting 4"
    };

    gfx_draw_string(buf, 6, 20, "Select Option:", COLOR_YELLOW, GFX_COLOR_TRANSPARENT, 1);

    for (int i = 0; i < 4; i++) {
        int y = 36 + (i * 18);
        bool is_sel = (i == my_ctx->sub_menu_selected);

        if (is_sel) {
            gfx_fill_rect(buf, 6, y, 116, 14, COLOR_CYAN);
            char line[32];
            snprintf(line, sizeof(line), "* %s", sub_items[i]);
            gfx_draw_string(buf, 10, y + 3, line, COLOR_BLACK, GFX_COLOR_TRANSPARENT, 1);
        } else {
            gfx_draw_rect(buf, 6, y, 116, 14, COLOR_DARKGRAY);
            char line[32];
            snprintf(line, sizeof(line), "  %s", sub_items[i]);
            gfx_draw_string(buf, 10, y + 3, line, COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);
        }
    }

    render_footer(buf, "UP/DN:Select", "[CANCEL]");

    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }
    return WG_NONE;
}

// 9) Display Button: 4개 버튼의 실시간 눌림 상태를 그래픽 박스로 표시
static widget_act wnd_display_button(uint16_t *buf, uint8_t* ctx, bool first_call) {
    gfx_clear(buf, COLOR_BLACK);
    render_header(buf, "BTN TEST");

    static const struct {
        button_id_t id;
        const char *name;
        int pin;
        int x;
        int y;
    } btns[] = {
        {BTN_UP,     "UP",     26, 44, 22},
        {BTN_DOWN,   "DOWN",   27, 44, 52},
        {BTN_CANCEL, "CANCEL", 28,  6, 82},
        {BTN_OK,     "OK",     29, 68, 82}
    };

    for (int i = 0; i < 4; i++) {
        bool down = button_is_down(btns[i].id);
        int x = btns[i].x;
        int y = btns[i].y;
        int w = (i >= 2) ? 54 : 40;
        int h = 24;

        if (down) {
            // 버튼 눌림 상태 (활성 녹색 배경)
            gfx_fill_rect(buf, x, y, w, h, COLOR_GREEN);
            gfx_draw_rect(buf, x, y, w, h, COLOR_WHITE);
            gfx_draw_string(buf, x + 4, y + 4, btns[i].name, COLOR_BLACK, GFX_COLOR_TRANSPARENT, 1);
            gfx_draw_string(buf, x + 4, y + 14, "PRESSED", COLOR_BLACK, GFX_COLOR_TRANSPARENT, 1);
        } else {
            // 버튼 뗌 상태 (회색 배경)
            gfx_fill_rect(buf, x, y, w, h, COLOR_DARKGRAY);
            gfx_draw_rect(buf, x, y, w, h, COLOR_LIGHTGRAY);
            gfx_draw_string(buf, x + 4, y + 4, btns[i].name, COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);
            char pin_str[16];
            snprintf(pin_str, sizeof(pin_str), "GP%d", btns[i].pin);
            gfx_draw_string(buf, x + 4, y + 14, pin_str, COLOR_YELLOW, GFX_COLOR_TRANSPARENT, 1);
        }
    }

    render_footer(buf, "Press Any Key", "[CANCEL]");

    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }
    return WG_NONE;
}

// ---------------------------------------------------------------------------
// 메뉴 위젯: context stack 기반 list menu
// ---------------------------------------------------------------------------
// ctx_buf 레이아웃:
//   [main_ctx] [menu_ctx] [자식 위젯 ctx ...]
//              ^-- p_ctx 가 가리키는 위치
// ---------------------------------------------------------------------------

static list_widget menus =
{
    .num_items = 9,
    .title = "ST7735",
    .item = {
        "LCD Test",
        "Show ID",
        "Show Time",
        "Show Color",
        "Show Pattern",
        "Show Progress",
        "Show Text",
        "Show Menu",
        "Show Button",
    },
    .item_func = {
        wnd_lcd_test,
        wnd_display_id,
        wnd_display_time,
        wnd_display_color,
        wnd_display_pattern,
        wnd_display_progress,
        wnd_display_text,
        wnd_display_menu,
        wnd_display_button,
    }
};

widget_act wnd_menu(uint16_t *buf, uint8_t* ctx, bool b_1st) {
    if (!buf) return WG_NONE;

    struct _menu_ctx {
        bool b_active;      // true: 메뉴 리스트 표시 중, false: 자식 위젯 활성
        int selected;       // 현재 선택된 항목 인덱스
        int scroll_top;     // 스크롤 시작 인덱스
    }* my_ctx = (void*)ctx;

    // 첫 진입: context 초기화 및 메뉴 리스트 그리기
    if (b_1st) {
        memset(my_ctx, 0x0, sizeof(struct _menu_ctx));
        my_ctx->b_active = true;
        my_ctx->selected = 0;
        my_ctx->scroll_top = 0;
        gfx_clear(buf, COLOR_BLACK);
        render_menu_list(buf, &menus, my_ctx->selected, my_ctx->scroll_top);
        return WG_NONE;
    }

    // 자식 위젯이 활성 상태인 경우 (b_active == false)
    if (!my_ctx->b_active) {
        widget_act ret = menus.item_func[my_ctx->selected](buf, (uint8_t*)(my_ctx + 1), false);
        if (WG_EXIT == ret) {
            my_ctx->b_active = true;
            gfx_clear(buf, COLOR_BLACK);
            render_menu_list(buf, &menus, my_ctx->selected, my_ctx->scroll_top);
        }
        return WG_NONE;
    }

    // 입력 처리
    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }
    else if (button_was_pressed(BTN_OK)) {
        // 선택된 항목의 자식 위젯 진입
        my_ctx->b_active = false;
        // 자식 위젯 첫 호출
        menus.item_func[my_ctx->selected](buf, (uint8_t*)(my_ctx + 1), true);
        return WG_NONE;
    }

    if (button_was_pressed(BTN_UP)) {
        if (my_ctx->selected > 0) {
            my_ctx->selected--;
            if (my_ctx->selected < my_ctx->scroll_top) {
                my_ctx->scroll_top = my_ctx->selected;
            }
        } else {
            // 맨 위에서 UP → 맨 아래로 래핑
            my_ctx->selected = menus.num_items - 1;
            if (menus.num_items > MENU_VISIBLE_COUNT) {
                my_ctx->scroll_top = menus.num_items - MENU_VISIBLE_COUNT;
            }
        }
    }

    if (button_was_pressed(BTN_DOWN)) {
        if (my_ctx->selected < menus.num_items - 1) {
            my_ctx->selected++;
            if (my_ctx->selected >= my_ctx->scroll_top + MENU_VISIBLE_COUNT) {
                my_ctx->scroll_top = my_ctx->selected - MENU_VISIBLE_COUNT + 1;
            }
        } else {
            // 맨 아래에서 DOWN → 맨 위로 래핑
            my_ctx->selected = 0;
            my_ctx->scroll_top = 0;
        }
    }

    // 메뉴 리스트가 활성 상태 (b_active == true)
    gfx_clear(buf, COLOR_BLACK);
    render_menu_list(buf, &menus, my_ctx->selected, my_ctx->scroll_top);

    return WG_NONE;
}


// ---------------------------------------------------------------------------
// LittleFS File Selector
// ---------------------------------------------------------------------------
#define MAX_LFS_FILES       32
#define MAX_PATH_LEN        128
#define MAX_NAME_LEN        24

typedef struct {
    char name[MAX_NAME_LEN];
    uint8_t type;       // LFS_TYPE_DIR (2) or LFS_TYPE_REG (1)
    uint32_t size;
} file_item_t;

typedef struct _file_selector_ctx {
    char cur_path[MAX_PATH_LEN];
    int num_items;
    int selected;
    int scroll_top;
    file_item_t items[MAX_LFS_FILES];
} file_selector_ctx;

static bool scan_directory(file_selector_ctx *ctx, const char *path) {
    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) {
        printf("LFS: Filesystem not mounted.\r\n");
        return false;
    }

    if (!path || path[0] == '\0') {
        strncpy(ctx->cur_path, "/", sizeof(ctx->cur_path) - 1);
    } else {
        strncpy(ctx->cur_path, path, sizeof(ctx->cur_path) - 1);
    }
    ctx->cur_path[sizeof(ctx->cur_path) - 1] = '\0';

    ctx->num_items = 0;
    ctx->selected = 0;
    ctx->scroll_top = 0;

    lfs_dir_t dir;
    int err = lfs_dir_open(lfs, &dir, ctx->cur_path);
    if (err) {
        printf("LFS: Failed to open dir '%s' (err: %d)\r\n", ctx->cur_path, err);
        return false;
    }

    // 루트 디렉터리가 아니면 상위 이동 항목("..")을 맨 앞에 추가
    bool is_root = (strcmp(ctx->cur_path, "/") == 0);
    if (!is_root) {
        strncpy(ctx->items[ctx->num_items].name, "..", MAX_NAME_LEN - 1);
        ctx->items[ctx->num_items].name[MAX_NAME_LEN - 1] = '\0';
        ctx->items[ctx->num_items].type = LFS_TYPE_DIR;
        ctx->items[ctx->num_items].size = 0;
        ctx->num_items++;
    }

    struct lfs_info info;
    while (ctx->num_items < MAX_LFS_FILES) {
        err = lfs_dir_read(lfs, &dir, &info);
        if (err <= 0) break; // 에러 또는 EOF

        // "." 및 ".."은 건너뜀 (..는 루트 아닐 때 이미 맨 앞에 수동 추가함)
        if (strcmp(info.name, ".") == 0 || strcmp(info.name, "..") == 0) {
            continue;
        }

        file_item_t *item = &ctx->items[ctx->num_items];
        strncpy(item->name, info.name, MAX_NAME_LEN - 1);
        item->name[MAX_NAME_LEN - 1] = '\0';
        item->type = info.type;
        item->size = info.size;
        ctx->num_items++;
    }

    lfs_dir_close(lfs, &dir);
    return true;
}

static void render_file_list(uint16_t *buf, file_selector_ctx *ctx) {
    // 1. Header: 타이틀바에 현재 디렉터리 경로 표시
    char title[32];
    snprintf(title, sizeof(title), "LFS:%s", ctx->cur_path);
    render_header(buf, title);

    int start_y = 16;
    int footer_y = LCD_HEIGHT - 14;
    int available_h = footer_y - start_y;
    int item_height = available_h / MENU_VISIBLE_COUNT;

    // 빈 디렉터리인 경우
    if (ctx->num_items == 0) {
        gfx_draw_string(buf, 12, 48, "(No Files)", COLOR_LIGHTGRAY, GFX_COLOR_TRANSPARENT, 1);
        render_footer(buf, "[00/00]", "[CANCEL]");
        return;
    }

    // 2. 항목 리스트 표시
    for (int i = 0; i < MENU_VISIBLE_COUNT; i++) {
        int item_idx = ctx->scroll_top + i;
        if (item_idx >= ctx->num_items) break;

        int y = start_y + (i * item_height);
        bool is_selected = (item_idx == ctx->selected);
        file_item_t *it = &ctx->items[item_idx];

        char display_str[32];
        if (it->type == LFS_TYPE_DIR) {
            snprintf(display_str, sizeof(display_str), "[D] %-10s", it->name);
        } else {
            snprintf(display_str, sizeof(display_str), "    %-10s", it->name);
        }

        if (is_selected) {
            gfx_fill_rect(buf, 2, y + 1, LCD_WIDTH - 10, item_height - 2, COLOR_WHITE);
            gfx_draw_string(buf, 4, y + (item_height - 8) / 2, display_str, COLOR_BLACK, GFX_COLOR_TRANSPARENT, 1);
        } else {
            gfx_fill_rect(buf, 2, y + 1, LCD_WIDTH - 10, item_height - 2, COLOR_BLACK);
            uint16_t text_color = (it->type == LFS_TYPE_DIR) ? COLOR_YELLOW : COLOR_LIGHTGRAY;
            gfx_draw_string(buf, 4, y + (item_height - 8) / 2, display_str, text_color, GFX_COLOR_TRANSPARENT, 1);
        }
    }

    // 3. 스크롤바 표시
    int track_x = LCD_WIDTH - 6;
    int track_y = start_y;
    int track_h = item_height * MENU_VISIBLE_COUNT;
    gfx_fill_rect(buf, track_x, track_y, 4, track_h, COLOR_DARKGRAY);

    if (ctx->num_items > 0) {
        int thumb_h = (track_h * MENU_VISIBLE_COUNT) / ctx->num_items;
        if (thumb_h < 4) thumb_h = 4;
        if (thumb_h > track_h) thumb_h = track_h;
        int max_scroll = ctx->num_items - MENU_VISIBLE_COUNT;
        int thumb_y = track_y;
        if (max_scroll > 0) {
            thumb_y += (ctx->scroll_top * (track_h - thumb_h)) / max_scroll;
        }
        gfx_fill_rect(buf, track_x, thumb_y, 4, thumb_h, COLOR_CYAN);
    }

    // 4. 하단 상태바
    char status_str[32];
    snprintf(status_str, sizeof(status_str), "[%02d/%02d]", ctx->selected + 1, ctx->num_items);
    render_footer(buf, status_str, "OK:Select");
}

/* File selector  
 * LittleFS 파일시스템을 탐색하여 디렉터리 이동 및 파일을 선택합니다.
 * 파일 선택 시 콘솔에 full path를 출력합니다.
 */
widget_act wnd_file(uint16_t *buf, uint8_t* ctx, bool b_1st, char* p_path) {
    if (!buf) return WG_NONE;

    file_selector_ctx *my_ctx = (file_selector_ctx*)ctx;

    // 첫 진입 시 초기화 및 디렉터리 스캔
    if (b_1st) {
        memset(my_ctx, 0, sizeof(file_selector_ctx));
        const char *start_dir = (p_path && p_path[0] != '\0') ? p_path : "/";
        scan_directory(my_ctx, start_dir);
        gfx_clear(buf, COLOR_BLACK);
        render_file_list(buf, my_ctx);
        return WG_NONE;
    }

    // 1. CANCEL 버튼: 상위로 빠져나가기
    if (button_was_pressed(BTN_CANCEL)) {
        return WG_EXIT;
    }

    // 2. OK 버튼: 디렉터리 진입 또는 파일 선택
    if (button_was_pressed(BTN_OK)) {
        if (my_ctx->num_items > 0) {
            file_item_t *sel = &my_ctx->items[my_ctx->selected];

            if (sel->type == LFS_TYPE_DIR) {
                // 디렉터리 처리
                if (strcmp(sel->name, "..") == 0) {
                    // 상위 디렉터리로 이동
                    char *last_slash = strrchr(my_ctx->cur_path, '/');
                    if (last_slash != NULL) {
                        if (last_slash == my_ctx->cur_path) {
                            // "/folder" -> "/"
                            my_ctx->cur_path[1] = '\0';
                        } else {
                            // "/folder/sub" -> "/folder"
                            *last_slash = '\0';
                        }
                    } else {
                        strcpy(my_ctx->cur_path, "/");
                    }
                    scan_directory(my_ctx, my_ctx->cur_path);
                } else {
                    // 하위 디렉터리로 진입
                    char new_path[MAX_PATH_LEN];
                    if (strcmp(my_ctx->cur_path, "/") == 0) {
                        snprintf(new_path, sizeof(new_path), "/%s", sel->name);
                    } else {
                        snprintf(new_path, sizeof(new_path), "%s/%s", my_ctx->cur_path, sel->name);
                    }
                    scan_directory(my_ctx, new_path);
                }
                gfx_clear(buf, COLOR_BLACK);
                render_file_list(buf, my_ctx);
                return WG_NONE;
            } else {
                // 파일 선택!
                char full_path[MAX_PATH_LEN];
                if (strcmp(my_ctx->cur_path, "/") == 0) {
                    snprintf(full_path, sizeof(full_path), "/%s", sel->name);
                } else {
                    snprintf(full_path, sizeof(full_path), "%s/%s", my_ctx->cur_path, sel->name);
                }

                if (p_path) {
                    strncpy(p_path, full_path, MAX_PATH_LEN - 1);
                    p_path[MAX_PATH_LEN - 1] = '\0';
                }
                return WG_EXIT;
            }
        }
    }

    // 3. UP 버튼: 커서 위로 이동
    if (button_was_pressed(BTN_UP)) {
        if (my_ctx->num_items > 0) {
            if (my_ctx->selected > 0) {
                my_ctx->selected--;
                if (my_ctx->selected < my_ctx->scroll_top) {
                    my_ctx->scroll_top = my_ctx->selected;
                }
            } else {
                // 맨 위에서 UP -> 맨 아래로 래핑
                my_ctx->selected = my_ctx->num_items - 1;
                if (my_ctx->num_items > MENU_VISIBLE_COUNT) {
                    my_ctx->scroll_top = my_ctx->num_items - MENU_VISIBLE_COUNT;
                } else {
                    my_ctx->scroll_top = 0;
                }
            }
        }
    }

    // 4. DOWN 버튼: 커서 아래로 이동
    if (button_was_pressed(BTN_DOWN)) {
        if (my_ctx->num_items > 0) {
            if (my_ctx->selected < my_ctx->num_items - 1) {
                my_ctx->selected++;
                if (my_ctx->selected >= my_ctx->scroll_top + MENU_VISIBLE_COUNT) {
                    my_ctx->scroll_top = my_ctx->selected - MENU_VISIBLE_COUNT + 1;
                }
            } else {
                // 맨 아래에서 DOWN -> 맨 위로 래핑
                my_ctx->selected = 0;
                my_ctx->scroll_top = 0;
            }
        }
    }

    // 화면 렌더링
    gfx_clear(buf, COLOR_BLACK);
    render_file_list(buf, my_ctx);

    return WG_NONE;
}

// 메뉴 목록에서 파일 선택기를 호출하기 위한 래퍼 함수
static widget_act wnd_menu_file_selector(uint16_t *buf, uint8_t* ctx, bool first_call) {
    return wnd_file(buf, ctx, first_call, NULL);
}

// ---------------------------------------------------------------------------
// PNG 파일 판별 및 이미지 뷰어 위젯
// ---------------------------------------------------------------------------
static bool is_png_file(const char *path) {
    if (!path) return false;
    size_t len = strlen(path);
    if (len < 4) return false;

    // 1. 확장자 체크 (.png / .PNG 등)
    const char *ext = path + len - 4;
    if (ext[0] == '.' &&
        (ext[1] == 'p' || ext[1] == 'P') &&
        (ext[2] == 'n' || ext[2] == 'N') &&
        (ext[3] == 'g' || ext[3] == 'G')) {
        return true;
    }

    // 2. 파일 헤더 시그니처 체크 (8바이트 PNG 매직 넘버)
    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) return false;

    lfs_file_t file;
    if (lfs_file_open(lfs, &file, path, LFS_O_RDONLY) != 0) {
        return false;
    }

    uint8_t sig[8];
    lfs_ssize_t rd = lfs_file_read(lfs, &file, sig, sizeof(sig));
    lfs_file_close(lfs, &file);

    if (rd == 8 &&
        sig[0] == 0x89 && sig[1] == 0x50 && sig[2] == 0x4E && sig[3] == 0x47 &&
        sig[4] == 0x0D && sig[5] == 0x0A && sig[6] == 0x1A && sig[7] == 0x0A) {
        return true;
    }

    return false;
}

static widget_act wnd_png_viewer(uint16_t *buf, uint8_t *ctx, bool b_1st, const char *path) {
    (void)ctx;
    if (!buf) return WG_NONE;

    if (b_1st) {
        gfx_clear(buf, COLOR_BLACK);

        if (!path || path[0] == '\0') {
            gfx_draw_string(buf, 10, 50, "No File", COLOR_RED, GFX_COLOR_TRANSPARENT, 1);
            render_footer(buf, "Invalid Path", "[CANCEL]");
            return WG_NONE;
        }

        lfs_t *lfs = lfs_pico_get_fs();
        if (!lfs) {
            gfx_draw_string(buf, 10, 50, "FS Error", COLOR_RED, GFX_COLOR_TRANSPARENT, 1);
            render_footer(buf, "Not Mounted", "[CANCEL]");
            return WG_NONE;
        }

        lfs_file_t file;
        int err = lfs_file_open(lfs, &file, path, LFS_O_RDONLY);
        if (err) {
            gfx_draw_string(buf, 10, 50, "Open Error", COLOR_RED, GFX_COLOR_TRANSPARENT, 1);
            char err_str[32];
            snprintf(err_str, sizeof(err_str), "Err: %d", err);
            gfx_draw_string(buf, 10, 65, err_str, COLOR_WHITE, GFX_COLOR_TRANSPARENT, 1);
            render_footer(buf, "Failed to Open", "[CANCEL]");
            return WG_NONE;
        }

        lfs_soff_t file_size = lfs_file_size(lfs, &file);
        if (file_size <= 0 || file_size > (128 * 1024)) { // 128KB 제한 (메모리 보호)
            lfs_file_close(lfs, &file);
            gfx_draw_string(buf, 10, 50, "File too large", COLOR_RED, GFX_COLOR_TRANSPARENT, 1);
            render_footer(buf, "Size limit", "[CANCEL]");
            return WG_NONE;
        }

        uint8_t *file_data = (uint8_t *)malloc(file_size);
        if (!file_data) {
            lfs_file_close(lfs, &file);
            gfx_draw_string(buf, 10, 50, "Out of Memory", COLOR_RED, GFX_COLOR_TRANSPARENT, 1);
            render_footer(buf, "malloc failed", "[CANCEL]");
            return WG_NONE;
        }

        lfs_file_read(lfs, &file, file_data, file_size);
        lfs_file_close(lfs, &file);

        // uPNG 디코딩
        upng_t *upng = upng_new_from_bytes(file_data, file_size);
        if (!upng) {
            free(file_data);
            gfx_draw_string(buf, 10, 50, "uPNG init err", COLOR_RED, GFX_COLOR_TRANSPARENT, 1);
            render_footer(buf, "Decode Error", "[CANCEL]");
            return WG_NONE;
        }

        upng_error decode_res = upng_decode(upng);
        free(file_data); // 원본 파일 버퍼 즉시 해제

        if (decode_res != UPNG_EOK) {
            char err_str[32];
            snprintf(err_str, sizeof(err_str), "Decode: %d", (int)decode_res);
            gfx_draw_string(buf, 10, 50, err_str, COLOR_RED, GFX_COLOR_TRANSPARENT, 1);
            upng_free(upng);
            render_footer(buf, "Decode Failed", "[CANCEL]");
            return WG_NONE;
        }

        unsigned img_w = upng_get_width(upng);
        unsigned img_h = upng_get_height(upng);
        upng_format fmt = upng_get_format(upng);
        const unsigned char *src = upng_get_buffer(upng);

        // 화면 중앙 배치 좌표 계산
        int offset_x = (LCD_WIDTH - (int)img_w) / 2;
        int offset_y = (LCD_HEIGHT - (int)img_h) / 2;

        if (fmt == UPNG_RGBA8) {
            for (int y = 0; y < (int)img_h; y++) {
                int sy = offset_y + y;
                if (sy < 0 || sy >= LCD_HEIGHT) continue;
                for (int x = 0; x < (int)img_w; x++) {
                    int sx = offset_x + x;
                    if (sx < 0 || sx >= LCD_WIDTH) continue;
                    const unsigned char *p = src + (y * img_w + x) * 4;
                    if (p[3] < 32) continue; // 투명 픽셀은 건너뜀
                    uint8_t r = p[0], g = p[1], b = p[2];
                    buf[sy * LCD_WIDTH + sx] = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
                }
            }
        } else if (fmt == UPNG_RGB8) {
            for (int y = 0; y < (int)img_h; y++) {
                int sy = offset_y + y;
                if (sy < 0 || sy >= LCD_HEIGHT) continue;
                for (int x = 0; x < (int)img_w; x++) {
                    int sx = offset_x + x;
                    if (sx < 0 || sx >= LCD_WIDTH) continue;
                    const unsigned char *p = src + (y * img_w + x) * 3;
                    uint8_t r = p[0], g = p[1], b = p[2];
                    buf[sy * LCD_WIDTH + sx] = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
                }
            }
        } else if (fmt == UPNG_LUMINANCE8) {
            for (int y = 0; y < (int)img_h; y++) {
                int sy = offset_y + y;
                if (sy < 0 || sy >= LCD_HEIGHT) continue;
                for (int x = 0; x < (int)img_w; x++) {
                    int sx = offset_x + x;
                    if (sx < 0 || sx >= LCD_WIDTH) continue;
                    uint8_t l = src[y * img_w + x];
                    buf[sy * LCD_WIDTH + sx] = ((l & 0xF8) << 8) | ((l & 0xFC) << 3) | (l >> 3);
                }
            }
        }

        upng_free(upng);
        return WG_NONE;
    }

    // 이미지가 표시된 상태에서 버튼을 누르면 종료
    if (button_was_pressed(BTN_CANCEL) || button_was_pressed(BTN_OK)) {
        return WG_EXIT;
    }

    return WG_NONE;
}


// ---------------------------------------------------------------------------
// 최상위 메인 화면 (대기/Standby)
// ---------------------------------------------------------------------------
static void render_main(uint16_t *buf, uint8_t* ctx, int win_id, bool b_1st) {
    switch(win_id)
    {
        case 0:
            wnd_display_progress(buf, ctx, b_1st);
            break;
        case 1:
            wnd_display_pattern(buf, ctx, b_1st);
            break;
        case 2:
            wnd_display_color(buf, ctx, b_1st);
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------------------
// Context buffer & 최상위 컨트롤러
// ---------------------------------------------------------------------------
// ctx_buf 레이아웃:
//   [main_ctx (8B)] [menu_ctx (12B)] [자식 위젯 ctx ...]
// ---------------------------------------------------------------------------
static uint8_t ctx_buf[2048];
static char s_selected_file[MAX_PATH_LEN];

typedef struct _main_ctx {
    bool b_active;  // true: standby 화면, false: 메뉴 위젯 활성
    int n_act_win;
} main_ctx;


void ui_init(void) {
    memset(ctx_buf, 0, sizeof(ctx_buf));
    memset(s_selected_file, 0, sizeof(s_selected_file));
    main_ctx* p = (main_ctx*)ctx_buf;
    p->b_active = true;
    p->n_act_win = 0;
}

#define NUM_MAIN_WIN        (3)
#define WIN_PNG_VIEWER      (10)

void ui_main(uint16_t* buf) {
    if (!buf) return;

    main_ctx* p_ctx = (main_ctx*)ctx_buf;

    button_update();

    if (p_ctx->b_active) {
        // Standby 화면
        if (button_was_pressed(BTN_OK)) {
            p_ctx->b_active = false;
            switch(p_ctx->n_act_win)
            {
                case 0:
                    s_selected_file[0] = '\0';
                    wnd_file(buf, (uint8_t*)p_ctx + sizeof(main_ctx), true, s_selected_file);
                    break;
                default:
                    wnd_menu(buf, (uint8_t*)p_ctx + sizeof(main_ctx), true);
                    break;
            }
        }
        else {
            bool b_1st = false;
            // Don't care about Button's direction.
            if (button_was_pressed(BTN_DOWN)) {
                p_ctx->n_act_win = (p_ctx->n_act_win + 1) % NUM_MAIN_WIN;
                b_1st = true;
            }
            else if(button_was_pressed(BTN_UP)) {
                p_ctx->n_act_win = (p_ctx->n_act_win + NUM_MAIN_WIN - 1) % NUM_MAIN_WIN;
                b_1st = true;
            }
            render_main(buf, (uint8_t*)(p_ctx + 1), p_ctx->n_act_win, b_1st);
        }
    }
    else {
        widget_act ret;
        // 메뉴 위젯 활성
        switch(p_ctx->n_act_win)
        {
            case 0:
                ret = wnd_file(buf, (uint8_t*)p_ctx + sizeof(main_ctx), false, s_selected_file);
                if(s_selected_file[0] != 0) {
                    printf("Sel: %s\n", s_selected_file);
                    if (is_png_file(s_selected_file)) {
                        p_ctx->n_act_win = WIN_PNG_VIEWER;
                        ret = wnd_png_viewer(buf, (uint8_t*)p_ctx + sizeof(main_ctx), true, s_selected_file);
                        s_selected_file[0] = 0;
                        break;
                    }
                    s_selected_file[0] = 0;
                }
                break;
            case WIN_PNG_VIEWER:
                ret = wnd_png_viewer(buf, (uint8_t*)p_ctx + sizeof(main_ctx), false, s_selected_file);
                break;
            default:
                ret = wnd_menu(buf, (uint8_t*)p_ctx + sizeof(main_ctx), false);
                break;
        }        
        if (ret == WG_EXIT) {
            // 메뉴에서 Exit → Standby 화면으로
            if (p_ctx->n_act_win == WIN_PNG_VIEWER) {
                p_ctx->n_act_win = 0;
            }
            p_ctx->b_active = true;
            render_main(buf, (uint8_t*)(p_ctx + 1), p_ctx->n_act_win, true);
        }
    }
}

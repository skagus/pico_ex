#ifndef UI_MENU_H
#define UI_MENU_H

#include <stdint.h>
#include <stdbool.h>

#define MENU_ITEM_COUNT     10
#define MENU_VISIBLE_COUNT  8

#define MAX_LIST_ITEM   (16)

typedef enum _widget_action {
    WG_NONE, // 아무 것도 하지 않음. 현재 화면 유지.
    WG_EXIT, // 이 화면 밖으로 (상위 복귀).
} widget_act;

typedef widget_act (*list_item_func)(uint16_t* fb, uint8_t* ctx, bool first_call);

typedef struct _list_widget {
    int num_items;
    char* title;
    char* item[MAX_LIST_ITEM];
    list_item_func item_func[MAX_LIST_ITEM];
} list_widget;

/**
 * @brief UI 시스템 초기화
 */
void ui_init(void);

/**
 * @brief 메인 UI 루프 (매 프레임 호출)
 * @param buf 렌더링 대상 128x128 프레임 버퍼
 */
void ui_main(uint16_t *buf);

/**
 * @brief LittleFS 파일 선택기 위젯
 * @param buf 렌더링 대상 프레임 버퍼
 * @param ctx 위젯 상태 context 버퍼
 * @param b_1st 첫 호출 여부
 * @param p_path 시작 디렉터리 경로 또는 선택된 파일 경로가 저장될 버퍼 (NULL 가능)
 * @return widget_act WG_NONE 또는 WG_EXIT
 */
widget_act wnd_file(uint16_t *buf, uint8_t* ctx, bool b_1st, char* p_path);

#endif // UI_MENU_H

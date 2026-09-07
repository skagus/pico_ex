#ifndef CDC_SHELL_H
#define CDC_SHELL_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// CDC Shell 초기화
void cdc_shell_init(void);

// 메인 루프에서 반복 호출 (논블로킹 CDC 입력 처리)
void cdc_shell_poll(void);

#ifdef __cplusplus
}
#endif

#endif // CDC_SHELL_H

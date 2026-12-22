#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
typedef struct {int RxState;} UART_HandleTypeDef;
typedef int TIM_HandleTypeDef;
typedef int HAL_StatusTypeDef;
typedef struct { unsigned TypeErase, PageAddress, NbPages; } FLASH_EraseInitTypeDef;
extern UART_HandleTypeDef huart1;
extern uint32_t tick;
#define HAL_OK 0
#define HAL_UART_STATE_READY 0
#define HAL_GetTick() tick
#define HAL_TIM_Base_Start_IT(t) ((void)(t))
#define HAL_GPIO_WritePin(p,n,v) ((void)(v))
#define HAL_GPIO_ReadPin(p,n) 0
#define HAL_UART_Receive_IT(h,b,n) (0)
int HAL_UART_Transmit_IT(UART_HandleTypeDef *,uint8_t *,uint16_t);
#define FLASH_TYPEERASE_PAGES 0
#define HAL_FLASH_Unlock() assert(0)
#define HAL_FLASH_Lock() assert(0)
#define HAL_FLASHEx_Erase(a,b) ((void)(a),(void)(b),1)
#define HAL_FLASH_Program(a,b,c) ((void)(b),(void)(c),1)
#define ResetMCU() assert(0)

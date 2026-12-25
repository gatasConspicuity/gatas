/*
 * FreeRTOS V202111.00
 * Copyright (C) 2020 Amazon.com, Inc. or its affiliates.  All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
 * the Software, and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
 * FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * http://www.FreeRTOS.org
 * http://aws.amazon.com/freertos
 *
 * 1 tab == 4 spaces!
 */

#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/*-----------------------------------------------------------
 * Application specific definitions.
 *
 * These definitions should be adjusted for your particular hardware and
 * application requirements.
 *
 * THESE PARAMETERS ARE DESCRIBED WITHIN THE 'CONFIGURATION' SECTION OF THE
 * FreeRTOS API DOCUMENTATION AVAILABLE ON THE FreeRTOS.org WEB SITE.
 *
 * See http://www.freertos.org/a00110.html
 *----------------------------------------------------------*/

/* Scheduler Related */
#define configUSE_PREEMPTION                    1
#define configUSE_TICKLESS_IDLE                 0
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configTICK_RATE_HZ                      ( ( TickType_t ) 1000 )
#define configMAX_PRIORITIES                    16
#define configMINIMAL_STACK_SIZE                ( configSTACK_DEPTH_TYPE ) 256
#define configUSE_16_BIT_TICKS                  0

#define configIDLE_SHOULD_YIELD                 1

/* Synchronization Related */
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
//#define configUSE_APPLICATION_TASK_TAG          0
#define configUSE_COUNTING_SEMAPHORES           1
#if GATAS_DEBUG == 1
#define configQUEUE_REGISTRY_SIZE               24
#else
#define configQUEUE_REGISTRY_SIZE               0
#endif
#define configUSE_QUEUE_SETS                    1
#define configUSE_TIME_SLICING                  1
#define configUSE_NEWLIB_REENTRANT              0
// todo need this for lwip FreeRTOS sys_arch to compile
#define configENABLE_BACKWARD_COMPATIBILITY     1
#define configNUM_THREAD_LOCAL_STORAGE_POINTERS 0

/* System */
#define configSTACK_DEPTH_TYPE                  uint32_t
#define configMESSAGE_BUFFER_LENGTH_TYPE        size_t

/* Memory allocation related definitions. */
#define configSUPPORT_STATIC_ALLOCATION         1
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#if defined(PICO_RP2350)
#define configTOTAL_HEAP_SIZE                   (200*1024)
#else
/* Static idle and timer task storage now lives in .bss, so return the equivalent
 * space from the FreeRTOS heap to the libc heap used for module allocation. */
#define configTOTAL_HEAP_SIZE                   (54*1024)
#endif
#define configAPPLICATION_ALLOCATED_HEAP        0

/* Hook function related definitions. */
#if GATAS_FREERTOS_DEBUG == 1
/* Hook function related definitions. */
#define configCHECK_FOR_STACK_OVERFLOW          2
#define configUSE_MALLOC_FAILED_HOOK            1
#define configUSE_DAEMON_TASK_STARTUP_HOOK      0

/* Run time and task stats gathering related definitions. */
#define configUSE_APPLICATION_TASK_TAG          0

// When configGENERATE_RUN_TIME_STATS is enabled FreeRTOS will collect runtime data
#define configGENERATE_RUN_TIME_STATS           0
// When configSHOW_RUN_TIME_STATS is 1, additional data is dumped to the UART when configGENERATE_RUN_TIME_STATS is 1, else it's just collected
#define configSHOW_RUN_TIME_STATS               ( configGENERATE_RUN_TIME_STATS )
#define configRECORD_STACK_HIGH_ADDRESS         1

#if configGENERATE_RUN_TIME_STATS == 1
#define configUSE_TRACE_FACILITY                1
#define configUSE_STATS_FORMATTING_FUNCTIONS    1
#define configRUN_TIME_COUNTER_TYPE uint32_t
void configureRuntimeStatsTimer();
configRUN_TIME_COUNTER_TYPE getRuntimeCounterValue();
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS() configureRuntimeStatsTimer()
#define portGET_RUN_TIME_COUNTER_VALUE() getRuntimeCounterValue()
#endif

#else
/* Run time and task stats gathering related definitions. */
/* Hook function related definitions. */
#define configCHECK_FOR_STACK_OVERFLOW          0
#define configUSE_MALLOC_FAILED_HOOK            0
#define configUSE_DAEMON_TASK_STARTUP_HOOK      0

/* Run time and task stats gathering related definitions. */
#define configGENERATE_RUN_TIME_STATS           0
// ##define configUSE_TRACE_FACILITY                0
#define configUSE_STATS_FORMATTING_FUNCTIONS    0
#define configUSE_APPLICATION_TASK_TAG          0
#endif

// Print the existing task runtime and stack-watermark report when requested.
#ifdef GATAS_FREERTOS_DIAGNOSTICS
#undef configGENERATE_RUN_TIME_STATS
#undef configSHOW_RUN_TIME_STATS
#undef configUSE_TRACE_FACILITY
#undef configUSE_STATS_FORMATTING_FUNCTIONS
#define configGENERATE_RUN_TIME_STATS           1
#define configSHOW_RUN_TIME_STATS               1
#define configUSE_TRACE_FACILITY                1
#define configUSE_STATS_FORMATTING_FUNCTIONS    1
#define configRUN_TIME_COUNTER_TYPE             uint32_t
#define configRECORD_STACK_HIGH_ADDRESS         1
void configureRuntimeStatsTimer(void);
configRUN_TIME_COUNTER_TYPE getRuntimeCounterValue(void);
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS() configureRuntimeStatsTimer()
#define portGET_RUN_TIME_COUNTER_VALUE() getRuntimeCounterValue()
#endif

// Use the existing microsecond timer without starting the UART diagnostics task.
#ifdef GATAS_MODE_S_PROFILE
#undef configGENERATE_RUN_TIME_STATS
#undef configSHOW_RUN_TIME_STATS
#define configGENERATE_RUN_TIME_STATS 1
#define configSHOW_RUN_TIME_STATS 0
void configureRuntimeStatsTimer(void);
uint32_t getRuntimeCounterValue(void);
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS() configureRuntimeStatsTimer()
#define portGET_RUN_TIME_COUNTER_VALUE() getRuntimeCounterValue()
#endif

/* Co-routine related definitions. */
#define configUSE_CO_ROUTINES                   0
#define configMAX_CO_ROUTINE_PRIORITIES         1

/* Software timer related definitions. */
#define configUSE_TIMERS                        1
#define configTIMER_TASK_PRIORITY               ( configMAX_PRIORITIES - 1 )
#define configTIMER_QUEUE_LENGTH                15
// 25-Nov-2026 Chsnge drorm 1024 to 128
// 22-Dec-2026 Chsnge drorm 128 to 160
#define configTIMER_TASK_STACK_DEPTH            160

/* Interrupt nesting behaviour configuration. */
/*
#define configKERNEL_INTERRUPT_PRIORITY         [dependent of processor]
#define configMAX_SYSCALL_INTERRUPT_PRIORITY    [dependent on processor and application]
#define configMAX_API_CALL_INTERRUPT_PRIORITY   [dependent on processor and application]
*/

#define configNUMBER_OF_CORES                   2
/* SMP (configNUMBER_OF_CORES > 1) only */
#define configTICK_CORE                         0
#define configRUN_MULTIPLE_PRIORITIES           1
#if configNUMBER_OF_CORES > 1
#define configUSE_CORE_AFFINITY                 1
#endif
#define configUSE_PASSIVE_IDLE_HOOK             0

/* Armv8-M */

/* Not currently supported */
#define configENABLE_MPU                        0
//#define configSYSTEM_CALL_STACK_SIZE            ( configSTACK_DEPTH_TYPE ) 512
#define configENABLE_FPU                        1
/* Not currently supported */
#define configENABLE_TRUSTZONE                  0
#define configRUN_FREERTOS_SECURE_ONLY          1
// see https://www.freertos.org/RTOS-Cortex-M3-M4.html
#define configMAX_SYSCALL_INTERRUPT_PRIORITY    16

/* RP2xxx specific */
// SDK sync primitives are FreeRTOS‑aware
#define configSUPPORT_PICO_SYNC_INTEROP         1
// SDK timing calls (sleep_ms, absolute_time, alarm pools, etc.) are FreeRTOS‑aware
#define configSUPPORT_PICO_TIME_INTEROP         1

#include <assert.h>
/* Define to trap errors during development. */
#define configASSERT(x)                         assert(x)

/* Set the following definitions to 1 to include the API function, or zero
to exclude the API function. */
#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               0
#define INCLUDE_vTaskDelete                     1
/* Used in pico-sdk/lib/lwip/contrib/ports/freertos/sys_arch.c */
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_vTaskDelayUntil                 0
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_eTaskGetState                   1
#define INCLUDE_xTimerPendFunctionCall          1
#define INCLUDE_xTaskAbortDelay                 0
#define INCLUDE_xTaskGetHandle                  1
#define INCLUDE_xTaskResumeFromISR              1
#define INCLUDE_xQueueGetMutexHolder            1

/* A header file that defines trace macro can be included here. */

/* Macro's to calculate wait times */
#define pdMS_TO_TICKS( x )     ( ( x ) / portTICK_PERIOD_MS )
#define TASK_DELAY_MS( x )     ( ( x ) / portTICK_PERIOD_MS )
#define TASK_DELAY_S( x )      ( ( x ) * 1000 / portTICK_PERIOD_MS )
#define TASK_DELAY_MIN( x )    ( ( x ) * 60 * 1000 / portTICK_PERIOD_MS )

/* Task priority and stack sizes that needed to be changed */
#define ASYNC_CONTEXT_DEFAULT_FREERTOS_TASK_STACK_SIZE ( configMINIMAL_STACK_SIZE + 6144 )
#define CYW43_TASK_STACK_SIZE ( configMINIMAL_STACK_SIZE + 1024 )
// Aircraft tracker MUST have higher priority (6 currently)
#define CYW43_TASK_PRIORITY ( tskIDLE_PRIORITY + 5 )
#endif /* FREERTOS_CONFIG_H */

/*============================================================
 * File: SystemMonitor_app.c
 *===========================================================*/
#include "systemMonitor_app.h"

#include <stddef.h>

#include "data_app.h"
#include "led_app.h"
#include "log.h"
#include "lptim.h"
#include "music_app.h"
#include "oled_ui.h"
#include "task.h"
#include "timers.h"
#include "user_TasksInit.h"
#include "weather_app.h"
extern QueueHandle_t OLED_UI_queue;
extern QueueHandle_t LED_cmd_queue;

/*
 * App-level monitor layer.
 * Keeps the remaining timeout actions behind a small shared facade.
 */

static const char *OLED_UI_EventName(UI_Event_t evt)
{
    switch (evt)
    {
    case UI_EVT_SHOW_ON:
        return "SHOW_ON";
    case UI_EVT_SHOW_OFF:
        return "SHOW_OFF";
    case UI_EVT_SLEEP_REQUEST:
        return "SLEEP_REQ";
    case UI_EVT_SYS_RUNNING:
        return "SYS_RUN";
    case UI_EVT_SYS_STOP:
        return "SYS_STOP";
    case UI_EVT_WEATHER_TIME_SYNC:
        return "WEATHER_SYNC";
    case UI_EVT_KEY_TIMEOUT:
        return "KEY_TIMEOUT";
    case UI_EVT_BULU_TIMEOUT:
        return "BULU_TIMEOUT";
    case UI_EVT_MUSIC_TIMEOUT:
        return "MUSIC_TIMEOUT";
    default:
        return "UI_EVT";
    }
}

static uint8_t OLED_UI_IsStateEvent(UI_Event_t evt)
{
    return (evt == UI_EVT_SHOW_ON || evt == UI_EVT_SLEEP_REQUEST) ? 1U : 0U;
}

static void OLED_UI_PruneStateEvents(void)
{
    UI_Event_t pending[10];
    UI_Event_t evt;
    UBaseType_t count;
    UBaseType_t keep = 0U;
    UBaseType_t i;

    if (OLED_UI_queue == NULL)
    {
        return;
    }

    count = uxQueueMessagesWaiting(OLED_UI_queue);
    if (count > (UBaseType_t)(sizeof(pending) / sizeof(pending[0])))
    {
        count = (UBaseType_t)(sizeof(pending) / sizeof(pending[0]));
    }

    for (i = 0U; i < count; i++)
    {
        if (xQueueReceive(OLED_UI_queue, &evt, 0) != pdPASS)
        {
            break;
        }

        if (!OLED_UI_IsStateEvent(evt))
        {
            pending[keep++] = evt;
        }
    }

    for (i = 0U; i < keep; i++)
    {
        (void)xQueueSend(OLED_UI_queue, &pending[i], 0);
    }
}

uint8_t OLED_UI_PostEvent(UI_Event_t evt, const char *source)
{
    BaseType_t status;

    if (OLED_UI_queue == NULL)
    {
        log_printf("[OLEDQ] drop %s src=%s queue=null\r\n",
                   OLED_UI_EventName(evt),
                   (source != NULL) ? source : "?");
        return 0U;
    }

    status = xQueueSend(OLED_UI_queue, &evt, 0);
    if (status != pdPASS)
    {
        log_printf("[OLEDQ] drop %s src=%s full=%lu\r\n",
                   OLED_UI_EventName(evt),
                   (source != NULL) ? source : "?",
                   (unsigned long)uxQueueMessagesWaiting(OLED_UI_queue));
        return 0U;
    }

    return 1U;
}

uint8_t OLED_UI_PostStateEvent(UI_Event_t evt, const char *source)
{
    UI_Event_t dropped_evt;

    if (!OLED_UI_IsStateEvent(evt))
    {
        return OLED_UI_PostEvent(evt, source);
    }

    if (OLED_UI_queue == NULL)
    {
        return 0U;
    }

    OLED_UI_PruneStateEvents();

    if (xQueueSend(OLED_UI_queue, &evt, 0) == pdPASS)
    {
        return 1U;
    }

    log_printf("[OLEDQ] compact for %s src=%s\r\n",
               OLED_UI_EventName(evt),
               (source != NULL) ? source : "?");

    while (xQueueReceive(OLED_UI_queue, &dropped_evt, 0) == pdPASS)
    {
        if (xQueueSend(OLED_UI_queue, &evt, 0) == pdPASS)
        {
            return 1U;
        }
    }

    log_printf("[OLEDQ] retry fail %s src=%s\r\n",
               OLED_UI_EventName(evt),
               (source != NULL) ? source : "?");
    return 0U;
}

static void MemDiag_LogTaskStack(const char *task_name, TaskHandle_t task_handle)
{
    UBaseType_t high_water_words;
    size_t high_water_bytes;

    if (task_handle == NULL)
    {
        log_printf("[MemDiag] %s hwm=n/a handle=null\r\n",
                   (task_name != NULL) ? task_name : "task");
        return;
    }

    high_water_words = uxTaskGetStackHighWaterMark(task_handle);
    high_water_bytes = ((size_t)high_water_words) * sizeof(StackType_t);

    /* High-water mark is reported in stack words, not bytes. */
    log_printf("[MemDiag] %s hwm=%lu words (%luB)\r\n",
               (task_name != NULL) ? task_name : "task",
               (unsigned long)high_water_words,
               (unsigned long)high_water_bytes);
}

static void OLEDIdleTimeout(TimerHandle_t xTimer)
{
    (void)xTimer;

    log_printf("[OLED] idle timeout\r\n");
    if (LED_cmd_queue != NULL)
    {
        LED_EVT_t evt = LED_EVT_STOP;
        xQueueSend(LED_cmd_queue, &evt, 0);
    }
    (void)OLED_UI_PostStateEvent(UI_EVT_SLEEP_REQUEST, "Monitor");
}

/**
 * @brief  Initialize app-level monitor items
 */
void UserMonitor_Init(void)
{
    Monitor_CreateEx(MON_OLED_IDLE, "OLED_IDLE", 30000, 1, OLEDIdleTimeout);
}

/**
 * @brief  Any input event counts as activity
 */
void Key_Event(void)
{
    LED_EVT_t led_t;
    LPTIM_ResetKeyIdle();
    if (g_music_ble_state.ble_connected)
    {
        led_t = LED_EVT_BLINK_RED;

        if (LED_cmd_queue != NULL)
        {
            xQueueSend(LED_cmd_queue, &led_t, 0);
        }
    }
    else
    {
        led_t = LED_EVT_BLINK_GREEN;
        if (LED_cmd_queue != NULL)
        {
            xQueueSend(LED_cmd_queue, &led_t, 0);
        }
    }

    if (g_music_ble_state.music_played == 0)
    {
        led_t = LED_EVT_BLINK_GREEN;
        if (LED_cmd_queue != NULL)
        {
            xQueueSend(LED_cmd_queue, &led_t, 0);
        }
    }
    else
    {
        led_t = LED_EVT_BREATH_GREEN;
        if (LED_cmd_queue != NULL)
        {
            xQueueSend(LED_cmd_queue, &led_t, 0);
        }
    }

    if (g_ui.oled_showing)
    {
        Monitor_Restart(MON_OLED_IDLE);
    }
}

void MemDiag_LogSnapshot(const char *tag)
{
    size_t free_heap;
    size_t min_free_heap;
    BaseType_t scheduler_state;

    free_heap = xPortGetFreeHeapSize();
    min_free_heap = xPortGetMinimumEverFreeHeapSize();
    scheduler_state = xTaskGetSchedulerState();

    log_printf("[MemDiag] ===== %s =====\r\n", (tag != NULL) ? tag : "snapshot");
    log_printf("[MemDiag] heap_free=%luB heap_min=%luB\r\n",
               (unsigned long)free_heap,
               (unsigned long)min_free_heap);
    if (scheduler_state == taskSCHEDULER_NOT_STARTED)
    {
        log_printf("[MemDiag] scheduler=not-started\r\n");
        return;
    }

    MemDiag_LogTaskStack("MusicFFTTask", MusicFFTTaskHandle);
    MemDiag_LogTaskStack("OLEDTask", OLEDTaskHandle);
    MemDiag_LogTaskStack("TransmitTask", TransmitTaskHandle);
}

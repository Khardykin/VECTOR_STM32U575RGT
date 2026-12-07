/**
  ******************************************************************************
  * @file    Menu_vector.h
  * @brief ОСНОВА слоя меню: машина экранов + жесты кнопок (по образцу
  *          Button_1/2/3_Menu и DisplayIndication из Menu_vector_2.c, docs/)
  *
  *          Какие экраны и статусы будут - ЕЩЁ НЕ ИЗВЕСТНО (автор), поэтому
  *          здесь только КАРКАС:
  *            screen_t   - набор экранов ПО ИМЕЮЩИМСЯ экспортам SquareLine
  *                         (Start/HeadMain/Measurements/Menu/TestSound);
  *                         новые экраны добавляются в enum + в таблицу
  *                         menu_screens[] в Menu_vector.c;
  *            gesture_t  - жесты кнопок (SHORT/LONG/DOUBLE/SHORT_LONG/FAKE),
  *                         декодируются из button_count (счёт в TIM3 1 кГц,
  *                         ставит EXTI) - логика один в один Menu_vector_2.c;
  *            menu_status - ЕДИНАЯ volatile-структура состояния (стиль
  *                         проекта: в Expressions одна строка);
  *            Menu_Draw()          - WEAK-хук: отрисовку подставит LVGL-порт
  *                         (этап 2c), каркас от графики не зависит.
  *                         Хука «входа на экран» НЕТ (замечание автора
  *                         п.1): стандартный паттерн DisplayIndication/LCD_Fill_Template,
  *                         экран перерисовывается ЦЕЛИКОМ каждый цикл, а
  *                         lv_screen_load порт делает внутри Menu_Draw() при
  *                         смене menu_status.screen.
  *
  *          Роли кнопок: Button1 (PB1) - вход/подтверждение/назад,
  *          Button3 (левая) - вверх/назад, Button2 (правая) - вниз/вперёд.
  *          Любой жест перезапускает TIMER_RTC_MAIN_RESET - авто-возврат на
  *          SCREEN_MAIN; по возврату dirty_data -> SaveConfig = 1 (Avis:
  *          Button_Menu()). Вызовы (замечание автора п.5 - по образцу
  *          indication_task_function из Avis_main.c): Menu_Init() - из
  *          Vector_Run_Pre_Init(); Vector_Run_Indication() - из потока LVGL
  *          Task (main_vector.c) по timer.flag_100ms, внутри по sys_state.power
  *          вызывает Menu_Run(). В Measure Task меню больше не живёт.
  *          Приоритет жестов ПОСТОЯННЫЙ (замечание автора п.3):
  *          Button1 > Button2 > Button3, внутри кнопки LONG > SHORT.
  ******************************************************************************
  */
#ifndef MENU_VECTOR_H
#define MENU_VECTOR_H

#include <stdint.h>
#include "config_device.h"   /* CONFIG_DISPLAY */
#include "vector_config.h"   /* VECTOR_MENU_* */

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_DISPLAY

/* Экраны = существующие экспорты SquareLine (Drivers/ui_Vector/screens).
   Соответствие «экран <-> статусы прибора» определит автор - enum и таблица
   menu_screens[] расширяются в одном месте.                                 */
typedef enum
{
  SCREEN_START = 0,        /* ui_ScreenStart        - заставка при включении  */
  //------------------------------------------------------------------------------
  SCREEN_MEASURE,     	/* ui_ScreenMeasurements - измерения               */
  //------------------------------------------------------------------------------
  SCREEN_MENU,             /* ui_ScreenMenu         - меню (скролл пунктов)   */
  //------------------------------------------------------------------------------
  SCREEN_SETTING,
  SCREEN_SETTING_PASSWORD,      /* ввод пароля для входа в Настройки         */
  SCREEN_SETTING_DATE,          /* настройка даты (LCD_Data)                  */
  SCREEN_SETTING_TIME,          /* настройка времени (LCD_Time)               */
  SCREEN_SETTING_LANGUAGE,      /* выбор языка (LCD_Language)                 */
  SCREEN_INFO_DEVICE,
  SCREEN_CONNECT_DEVICE,        /* список типов оборудования (4 пункта)      */
  SCREEN_CONNECT_DEVICE_LIST,   /* устройства выбранного типа: номер + MAC   */
  SCREEN_CONNECT_DEVICE_MAC,    /* окно подтверждения MAC выбранной строки   */
  //------------------------------------------------------------------------------
  SCREEN_VOICE_MESSAGE,
  SCREEN_TEXT_MESSAGE,
  //------------------------------------------------------------------------------
  SCREEN_COUNTDOWN_SHUTDOWN,  /* обратный отсчёт выключения (удержание) */
  SCREEN_COUNTDOWN_SOS,       /* обратный отсчёт SOS (удержание)        */
  SCREEN_COUNTDOWN_IMIT,      /* обратный отсчёт АВТОВЫКЛЮЧЕНИЯ (имитация,
                                 без проверки удержания кнопки; Avis:
                                 STATE_SCREEN_COUNTDOWN_IMIT)            */
  //------------------------------------------------------------------------------
  SCREEN_CHARGE_CRITICAL,     /* заряд при ВЫКЛЮЧЕННОМ приборе: критический
                                 заряд - панель заголовка без кнопок,
                                 ui_LabelHeadEnter «Низкий заряд батареи»,
                                 ui_LabelSetEnter - текущее значение заряда  */
  SCREEN_CHARGE_ON,           /* заряд при ВЫКЛЮЧЕННОМ приборе: идёт зарядка -
                                 ui_LabelHeadEnter «Зарядка», ui_LabelSetEnter -
                                 текущее значение заряда                    */

  SCREEN_COUNT
} screen_t;

enum PASSWORD_OPTION
{
	PASSWORD_CONNECT_NUM = 0,
	PASSWORD_CONNECT = 555,
	PASSWORD_SETTING_NUM = 1,
	PASSWORD_SETTING = 534,
};

/* Жесты кнопок (Avis: STATE_BUTTON_AVIS). */
typedef enum
{
  GEST_NONE = 0,
  GEST_SHORT,              /* короткое нажатие                                */
  GEST_LONG,               /* удержание >= VECTOR_MENU_PRESS_LONG_MS          */
  GEST_DOUBLE,             /* два коротких подряд (< VECTOR_MENU_DOUBLE_MS)   */
  GEST_SHORT_LONG,         /* короткое, затем длинное в окне DOUBLE           */
  GEST_FAKE                /* короче антидребезга                             */
} gesture_t;

/* ЕДИНОЕ состояние меню (в Expressions - одна строка `menu_status`).        */
typedef struct
{
  volatile uint8_t  screen;             /* screen_t текущий экран            */
  volatile uint8_t  screen_prev;        /* предыдущий (для «назад»)          */
  volatile uint8_t  state_menu;         /* ОДНО поле на две сущности (экономия
                                           памяти): страница SCREEN_MEASURE либо
                                           курсор SCREEN_MENU. При любом
                                           переходе MEASURE<->MENU сбрасывается
                                           в 0 (Menu_GoTo); возврат из
                                           INFO/SETTING в MENU курсор хранит.  */
  volatile uint8_t  state_submenu;      /* позиция внутри пункта (резерв)    */
  volatile uint8_t  connect_dev;        /* тип устройства, выбранного в
                                           «Контроль подключенного
                                           оборудования» (0..3): задаёт список
                                           SCREEN_CONNECT_DEVICE_LIST и
                                           восстанавливается при возврате      */
  volatile uint8_t  connect_row;        /* строка списка устройств, для которой
                                           открыто окно MAC
                                           (SCREEN_CONNECT_DEVICE_MAC)         */
  volatile uint8_t  dirty_data;         /* конфиг меняли -> SaveConfig=1 при
                                           возврате на SCREEN_MAIN (Avis)    */
  volatile uint8_t  gestures[3];        /* gesture_t кнопок 1..3: ставит
                                           Menu_Run(), снимает Menu_Gesture()*/
  volatile uint32_t cnt_gestures[3];    /* всего жестов по кнопкам (отладка) */
  volatile uint32_t last_gesture_ms;    /* метка последнего жеста            */
  volatile uint32_t screen_since_ms;    /* когда вошли на текущий экран      */
  volatile uint32_t cnt_screens;        /* всего переходов                   */
} menu_status_t;

extern volatile menu_status_t menu_status;

extern time_t   tmp_current; // Время текущее
/* Инициализация: SCREEN_START, сброс жестов/таймеров. КОНТЕКСТ: поток
   Measure Task (из Vector_Run_Pre_Init, один раз).                          */
void Menu_Init(void);

/* Цикл меню: декодирование жестов кнопок 1..3, навигация по screen_t,
   авто-возврат на SCREEN_MAIN по TIMER_RTC_MAIN_RESET, dirty_data ->
   SaveConfig, вызов Menu_Draw(). КОНТЕКСТ: поток Measure Task, каждый
   проход (50 мс). НЕ блокируется.                                           */
void Menu_Run(void);
void Critical_Battery_System(void);   /* автовыключение по критическому заряду */
void DisplayChargeIndicationTurnOff(void); /* экран заряда в OFF (Avis)       */

void Button_Run_Backlight(void);

/* Перейти на экран (счётчики + лог; отрисовка - следующий цикл Menu_Draw).
   КОНТЕКСТ: поток LVGL Task (indication).                                   */
void Menu_GoTo(uint8_t screen);

/* Забрать готовый жест кнопки (1..3): возвращает gesture_t и гасит его.
   Для внешних потребителей (например, тест звука/отключение по LONG).
   КОНТЕКСТ: поток.                                                          */
uint8_t Menu_Gesture(uint8_t button);

/* Сброс состояния кнопок и декодера: ожидающие короткие клики, взведённые
   двойные, подавление отпускания после LONG, слоты жестов и ОБЕ структуры
   одной физической кнопки PB1 (button1 + button_sos). button_pressed не
   трогается - им владеет подсветка (Button_Run_Backlight).
   Звать при выключении/включении прибора (Menu_TurnOff, Button_Run_Start) и
   при старте/отмене/завершении обратного отсчёта (выключение, SOS): иначе
   отпускание или новое нажатие дадут «призрачный» SHORT/DOUBLE, а счётчик
   button_sos досчитает до SOS после включения.
   КОНТЕКСТ: поток LVGL Task (Menu_Run/Menu_TurnOff/Button_Run_Start),
   до планировщика - Menu_Init (без блокировок).                             */
void Menu_ResetButtons(void);

/* Точки отрисовки/цикла (Menu_Draw с коммита автора «up menu tft» - НЕ weak):
   Menu_Draw()        - аналог DisplayIndication из Avis: ЦЕЛИКОМ обновляет
                        экран каждый проход (время, LCD_Fill_Template - смена
                        экрана/поворот/язык, LCD_Battery с фазой мигания,
                        покранный switch LCD_Menu/LCD_SubMenuInfo/
                        LCD_SubMenuSetting, ui_apply_visibility).
   Vector_Run_Indication() - аналог Avis_Run_Indication: switch(sys_state.power),
                        ON/ON_1 -> Menu_Run(); OFF -> Button_Run_Start()
                        (включение долгим нажатием + ui_lv_init); вызывается
                        из LVGL Task по timer.flag_100ms (100 мс).          */
void Menu_Draw(void);
void Vector_Run_Indication(void);

#endif /* CONFIG_DISPLAY */

#ifdef __cplusplus
}
#endif

#endif /* MENU_VECTOR_H */

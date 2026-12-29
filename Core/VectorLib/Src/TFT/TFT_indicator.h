/**
  ******************************************************************************
  * @file    TFT_indicator.h
  * @brief   API слоя индикации (Avis): экраны, меню, LVGL-виджеты
  ******************************************************************************
  */
#ifndef __TFT_IND_H__
#define __TFT_IND_H__

#include <time.h>
#include <stdbool.h>
#include "lvgl.h"
#include "shared_macros.h"
#include "shared_types.h"

//===========================================================================================================================
#define BUF_SIZE ((TFT_WIDTH * TFT_HEIGHT / 4))
#define MAX_ERROR_QUEUE 20
#define ERRORS_PER_PAGE 4   /* сколько ошибок показываем одновременно (каждая с новой строки) */

/* --- Размеры/константы экранов индикации (перенесены из TFT_indicator.c,
   чтобы структуры заголовка и код ссылались на ОДНИ значения) --- */
#define INFO_LINE_HEIGHT            (17)
#define MENU_LINE_HEIGHT            (36)   /* проектная высота строки меню, ui_ScreenMenu.c */
/* Экран «Сообщения» (чат, LCD_SubMenuChat): оценка числа строк и ширина label.
   Шрифт number14, панель 308 px -> ~CHAT_CHARS_PER_LINE символов в строке;
   строк на странице - CHAT_MAX_LINES (сообщения НЕ разрываются между
   страницами - показываем ЦЕЛОКОМ). CHAT_LABEL_WIDTH - ширина ui_LabelLeft0
   с учётом отступов панели. */
#define CHAT_CHARS_PER_LINE         (38u)
#define CHAT_MAX_LINES              (7u)
/* Высота Panel0 экрана чата - СРАЗУ МАКСИМУМ (CHAT_MAX_LINES строк), не зависит
   от числа сообщений: фон панели стабилен, даже когда сообщений нет. */
#define CHAT_PANEL_HEIGHT           (((int32_t)CHAT_MAX_LINES * INFO_LINE_HEIGHT) + 25)
#define CHAT_LABEL_WIDTH            (300)
#define LCD_BATTERY_CHARGE_HOLD_MS  (1500u)
#define MEAS_VALUE_SZ               (16u)
#define MEAS_NAME_SZ                (192u)  /* вмещает страницу ошибок (ERRORS_PER_PAGE строк) */
#define MEAS_UNITS_SZ               (24u)
#define MEAS_NO_DATA                "--"

/* Панель экрана измерений (LCD_Measure/meas_layout): высота, ширины и X. */
#define MEAS_PANEL_H         (144)
#define MEAS_PANEL_W_HALF    (152)
#define MEAS_PANEL_W_FULL    (311)
#define MEAS_PANEL_X_LEFT    (-79)
#define MEAS_PANEL_X_RIGHT   (80)
#define MEAS_PANEL_X_FULL    (0)

/* Индексы величин для info_fmt_env() - порядок как в env_labels: T, H, P. */
#define INFO_ENV_TEMP               (0u)
#define INFO_ENV_HUM                (1u)
#define INFO_ENV_PRESS              (2u)
//===========================================================================================================================
#define SET_MIRAX(c)      ui_next_state.mirax   = !c

#define SET_LORA(c)       ui_next_state.lora    = !c
#define SET_LORA_MESH(c)  ui_next_state.lora_mesh    = !c
#define SET_WIFI(c)        ui_next_state.wifi     = !c
#define SET_GPS(c)        ui_next_state.gps     = !c
#define SET_BLE(c)        ui_next_state.ble     = !c
#define SET_EXCHANGE(c)   ui_next_state.exchange   	= !c
#define SET_LTE_VEC(c)    ui_next_state.lte_vec = !c

//===========================================================================================================================
enum {
	ROLLER_INFO = 0,
	ROLLER_SETTING,
	ROLLER_CONNECT_DEVICE,
	ROLLER_PASSWORD,
	ROLLER_TIME,
	ROLLER_DATA,
	ROLLER_DATATIME,
	ROLLER_TURN_OFF,
	ROLLER_SOS,
	ROLLER_SOS_ON,
	ROLLER_SOS_OFF,
	ROLLER_LANGUAGE,
	ROLLER_END
};

enum {
	ROLLER_HEAD_NEXT = 0,
	ROLLER_HEAD_SAVE,
	ROLLER_HEAD_NEW,		/* «Новый» / «Назад» (окно подтверждения MAC) */
	ROLLER_HEAD_END
};

enum {
	MEAS_NONE = 0,		/* панель не участвует в этой странице (скрыта)        */
	MEAS_DEFAULT,		/* первоначальная настройка (раскладка из дизайна)     */
	MEAS_TEMP,		/* температура воздуха                                 */
	MEAS_HUM,		/* влажность                                           */
	MEAS_PRESS,		/* атмосферное давление                                */
	MEAS_COORD,		/* координаты: широта + долгота, панель на весь экран  */
	MEAS_AQI,		/* индекс качества воздуха                             */
	MEAS_HEART,		/* пульс, панель на весь экран                         */
	MEAS_VOICE,		/* голосовые сообщения (только иконка)                 */
	MEAS_CHAT,		/* текстовые сообщения/чат (только иконка)             */
	MEAS_RSSI,		/* уровень сигнала                                     */
	MEAS_SAT,		/* количество спутников                                */
	MEAS_ERR,		/* строка текущей ошибки, панель на весь экран         */
	MEAS_ST_LORA,	/* статус лора*/
	MEAS_MODE_END
};

//--------------------------------------------------------------------------------------------------------------
typedef struct {
    bool mirax;
    bool bar_load;
    bool info_str;
    bool head_enter;

    // Иконки индикации
    bool lora;
    bool lora_mesh;
    bool wifi;
    bool gps;
    bool ble;
    bool exchange;
    bool lte_vec;
} ui_visibility_state_t;

typedef struct {
    uint8_t channel;      // 0xFF для системных, 0xFE для LORA, 0xFD для тревог
    uint8_t category;     // 1=системная, 2=LORA, 3=тревога
    uint8_t error_bit;    // Номер бита ошибки или статус LORA
    uint16_t key;         // Уникальный ключ: (category<<8)|(channel<<4)|bit
} error_queue_item_t;

/* Структуризация глобального контекста индикации */
typedef struct {
    error_queue_item_t queue[MAX_ERROR_QUEUE];
    char current_text[192];   /* страница до ERRORS_PER_PAGE ошибок, каждая с новой строки */
    uint8_t count;
    uint8_t display_index;
    uint32_t last_hash;
} lcd_error_context_t;

typedef struct {
    uint8_t last_lang;
    uint8_t rotation;
    uint8_t rotation_old;
    uint8_t total_info_pages;
    uint8_t total_device_rows;   /* строк в текущем списке устройств
                                    (LCD_SubMenuDeviceList); предел курсора
                                    state_submenu в menu_navigate - аналог
                                    total_info_pages для INFO */
    uint8_t device_win_start;    /* первая строка окна списка устройств: окно
                                    следует за курсором только при выходе за
                                    границу (вниз - курсор внизу, вверх - вверху) */
    uint8_t total_setting_rows;  /* пунктов в меню настроек (LCD_SubMenuSetting);
                                    предел курсора state_submenu в menu_navigate -
                                    аналог total_info_pages/total_device_rows */
    uint8_t total_chat_pages;    /* страниц списка сообщений сервера (чат,
                                    LCD_SubMenuChat): предел листания
                                    state_submenu в menu_navigate */
} lcd_system_state_t;

typedef struct {
    uint16_t charge_count;
    uint16_t charge_flag;
} lcd_battery_anim_t;

//===========================================================================================================================
/* Экспорт сгруппированных контекстов */
extern ui_visibility_state_t ui_next_state;
extern lcd_error_context_t     lcd_err;
extern lcd_system_state_t    lcd_sys;
extern lcd_battery_anim_t   lcd_bat;

//===========================================================================================================================
// Функции работы с очередью ошибок
extern void LCD_UpdateErrorDisplay(SNS_CFG *pSnsCfg, uint8_t state_flashing);
extern void LCD_BuildErrorQueue(SNS_CFG *pSnsCfg);
//===========================================================================================================================
extern void ui_lv_init(void);
extern void ui_set_obj_hidden(lv_obj_t * obj, bool hide);
extern uint16_t LCD_Fill_Template(SNS_CFG *pSnsCfg);
extern void LCD_Image_SET(uint8_t state);
extern void ui_reset_visibility_flags(void);
extern void ui_apply_visibility(void);
extern void LCD_RadioIcon(void);

//===========================================================================================================================
extern void LCD_Menu(uint8_t num);
extern void LCD_SubMenu_Single(uint8_t num, uint16_t roller);
extern void LCD_SubMenuInfo(SNS_CFG *pSnsCfg, uint8_t num);
/* Экран «Сообщения» (чат, SCREEN_TEXT_MESSAGE): список текстовых сообщений
   сервера - время слева, текст справа (как INFO). num - страница (state_submenu);
   число страниц публикует в lcd_sys.total_chat_pages. */
extern void LCD_SubMenuChat(SNS_CFG *pSnsCfg, uint8_t num);
/* Экран голосовых сообщений (SCREEN_VOICE_MESSAGE) - задел автора (заглушка). */
extern void LCD_SubMenuVoice(uint8_t num);
extern void LCD_SubMenuSetting(SNS_CFG *pSnsCfg, uint8_t num);
extern void LCD_SubMenuConnect(SNS_CFG *pSnsCfg, uint8_t num);
/* Список устройств выбранного типа (SCREEN_CONNECT_DEVICE_LIST): dev - тип
   (0..3, num_connect_device[]), num - курсор строки (state_submenu). Считает
   и публикует lcd_sys.total_device_rows для навигации. */
extern void LCD_SubMenuDeviceList(uint8_t dev, uint8_t num);
/* Всплывающее окно подтверждения MAC (SCREEN_CONNECT_DEVICE_MAC): читает MAC
   сканером интерфейса (LCD_MacScan) и показывает его в панели ввода.
   btn - выбранная кнопка (0 = «Новый», 1 = «Назад»). */
extern void LCD_MacInput(uint8_t btn);
/* MAC, считанный с интерфейса связи (сканер пока не реализован - нули). */
extern void LCD_MacScan(uint8_t *mac);
extern uint8_t LCD_MacScanGet(uint8_t *mac);
/* Сохранить MAC в таблицу используемых адресов (заглушка: таблицы пока нет). */
extern void LCD_MacStore(uint8_t dev, uint8_t idx, const uint8_t mac[6]);
/* Окно выбора языка (SCREEN_SETTING_LANGUAGE): lang - RUS/EN, rank - 0 поле
   языка, 1 «Сохранить» (Ok), 2 «Отмена» (Back); выбранная позиция подсвечена. */
extern void LCD_Language(uint8_t lang, uint8_t rank);
/* Окно ввода пароля (SCREEN_SETTING_PASSWORD): value - набранное число (3
    разряда), rank - 0..2 разряды числа, 3 «Подтвердить» (Ok), 4 «Отмена»
    (Back); разряд мигает по фазе state_flashing. */
extern void LCD_Password(uint16_t value, uint8_t rank, uint8_t state_flashing);

//===========================================================================================================================
extern void LCD_Measure(uint8_t panel, uint8_t mode, const char *value, const char *name, const char *units);
extern void LCD_MeasureScreen(uint8_t num);
extern void LCD_Battery(uint16_t precent, uint16_t state_flashing);
/* Индикация заряда при выключенном приборе (DisplayChargeIndicationTurnOff):
   панель заголовка БЕЗ кнопок. critical != 0 - «Низкий заряд батареи»;
   иначе - заголовок «Зарядка» + значение заряда (percent, "NN%"). */
extern void LCD_ChargeIndication(uint8_t critical, uint16_t percent);

//===========================================================================================================================
/* Синхронизированные сигнатуры функций ввода */
extern void LCD_DataTime(struct tm *tm_ptr, uint8_t rank, uint8_t state_flashing);
extern void LCD_Data(struct tm *tm_ptr, uint8_t rank, uint8_t state_flashing);
extern void LCD_Time(struct tm *tm_ptr, uint8_t rank, uint8_t state_flashing);
extern void LCD_TimeHead(struct tm *tm_ptr);

//===========================================================================================================================
extern void LCD_CountdownSetTimer(uint32_t data, uint16_t roller);
extern void LCD_CountdownToSOS(uint32_t data, uint32_t state);
extern void LCD_CountdownToShutdown(uint32_t data);
extern void LCD_CountdownToWarm(uint32_t data);
extern void LCD_ToWarm(SNS_CFG *pSnsCfg, uint16_t num, uint8_t chan);
extern void LCD_Firmware(void);
extern void LCD_Digit_int_flashing_password(uint32_t data, uint8_t rank, uint8_t state_flashing);

#endif // __TFT_IND_H__

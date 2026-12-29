/**
  ******************************************************************************
  * @file    TFT_indicator.c
  * @brief   Слой индикации прибора из Avis (CONFIG_TYPE_LCD_TFT == 1)
  ******************************************************************************
  */
#include "main_vector.h"
#include "TFT_indicator.h"

#if (CONFIG_TYPE_LCD_TFT == 1)

static uint16_t  buf_lcd[BUF_SIZE] __attribute__((aligned(4)));
static uint16_t  buf_lcd2[BUF_SIZE] __attribute__((aligned(4)));

lv_display_t * disp;
//------------------------------------------------------------------------------
uint8_t str_lcd[30] = {0};
uint8_t str_lcd_text[100] = {0};
uint8_t len_str = 0;

//------------------------------------------------------------------------------
uint32_t color_Chan[5] = {0xFFFFFF, 0xFF0000, 0xF9D547, 0x2ECC71, 0xEFEFF4}; // белый красный желтый зеленый фон
uint32_t color_background[3] = {0x215CA2, 0xFFFFFF}; // синий белый
uint32_t color_text[3] = {0xFFFFFF, 0x000000}; // белый черный
//------------------------------------------------------------------------------
#if ((DEVICE_NUMBER == Dev1))
    const char Device_Label[2][15] = {
        [MIRAX] = "Vector",
        [BACS]  = "VecBACS"
    };
    const char SN_Label_Prefix[2][10] = {
        [MIRAX] = "VEC",
        [BACS]  = "VEC"
    };
#endif

//------------------------------------------------------------------------------
typedef struct {
	uint8_t state;
	lv_obj_t ** screen_obj;
	void (*init_func)(void);
} screen_map_t;

static const screen_map_t scr_map[] = {
	{SCREEN_START,  		&ui_ScreenStart,	ui_ScreenStart_screen_init},
	{SCREEN_MEASURE,		&ui_ScreenMeasurements,      ui_ScreenMeasurements_screen_init},
	{SCREEN_MENU,			&ui_ScreenMenu,		ui_ScreenMenu_screen_init},
	{SCREEN_INFO_DEVICE,	&ui_ScreenMenu,		ui_ScreenMenu_screen_init},
	{SCREEN_SETTING,    	&ui_ScreenMenu,		ui_ScreenMenu_screen_init},
	{SCREEN_SETTING_PASSWORD, &ui_ScreenStart,	ui_ScreenStart_screen_init},
	{SCREEN_SETTING_DATE, &ui_ScreenStart,	ui_ScreenStart_screen_init},
	{SCREEN_SETTING_TIME, &ui_ScreenStart,	ui_ScreenStart_screen_init},
	{SCREEN_SETTING_LANGUAGE, &ui_ScreenStart,	ui_ScreenStart_screen_init},
	{SCREEN_CONNECT_DEVICE, &ui_ScreenMenu,		ui_ScreenMenu_screen_init},
	{SCREEN_CONNECT_DEVICE_LIST, &ui_ScreenMenu,	ui_ScreenMenu_screen_init},
	{SCREEN_CONNECT_DEVICE_MAC, &ui_ScreenStart,	ui_ScreenStart_screen_init},
	{SCREEN_VOICE_MESSAGE,  &ui_ScreenMenu,     ui_ScreenMenu_screen_init},
	{SCREEN_TEXT_MESSAGE,   &ui_ScreenMenu,     ui_ScreenMenu_screen_init},
	{SCREEN_COUNTDOWN_SHUTDOWN, &ui_ScreenStart, ui_ScreenHeadMain_screen_init},
	{SCREEN_COUNTDOWN_SOS,      &ui_ScreenStart, ui_ScreenHeadMain_screen_init},
	{SCREEN_COUNTDOWN_IMIT,     &ui_ScreenStart, ui_ScreenHeadMain_screen_init},
	{SCREEN_CHARGE_CRITICAL,    &ui_ScreenStart, ui_ScreenHeadMain_screen_init},
	{SCREEN_CHARGE_ON,          &ui_ScreenStart, ui_ScreenHeadMain_screen_init},
};

//------------------------------------------------------------------------------
typedef struct {
    const char * ok_key;
    const char * back_key;
    int16_t width;
    int16_t ok_x;
    int16_t back_x;
    int16_t ok_y;
    int16_t back_y;
    lv_align_t align_ok;
    lv_align_t align_back;
} ui_button_cfg_t;

static const ui_button_cfg_t btn_table[ROLLER_HEAD_END] = {
    [ROLLER_HEAD_NEXT] 		= {"Далее", "Назад", 100, 8, -8, 0, 0, LV_ALIGN_BOTTOM_RIGHT, LV_ALIGN_BOTTOM_LEFT},
    [ROLLER_HEAD_SAVE] 		= {"Сохранить", "Отмена", 100, 8, -8, 0, 0, LV_ALIGN_BOTTOM_RIGHT, LV_ALIGN_BOTTOM_LEFT},
	[ROLLER_HEAD_NEW]       = {"Новый", "Назад", 100, 8, -8, 0, 0, LV_ALIGN_BOTTOM_RIGHT, LV_ALIGN_BOTTOM_LEFT},
};

static const char* const text_labels[ROLLER_END] = {
    [ROLLER_INFO]               = "Информация",
    [ROLLER_SETTING]            = "Настройка",
    [ROLLER_CONNECT_DEVICE]     = "Контроль подключенного оборудования",
    [ROLLER_PASSWORD]     		= "Введите пароль",
    [ROLLER_TIME]         		= "Время",
    [ROLLER_DATA]      			= "Дата",
    [ROLLER_DATATIME]  			= "Дата и время",
	[ROLLER_TURN_OFF]     		= "Выключение",
	[ROLLER_SOS]      			= "SOS",
	[ROLLER_SOS_ON]   			= "SOS ON",
	[ROLLER_SOS_OFF]  			= "SOS OFF",
	[ROLLER_LANGUAGE]  			= "Язык",
};

const char * env_labels[2][3] = {
    { "Температура",  "Давление", "Влажность" },
    { "Temperature",  "Pressure", "Humidity"  }
};

/* Устройства подменю «Контроль подключенного оборудования» (LCD_SubMenuConnect).
   Порядок = порядок строк списка; число элементов задаёт предел курсора
   state_submenu в Menu_vector.c (MENU_CONNECT_ROWS = 4). */
static const char * const num_connect_device[4] = { "Газоанализатор", "СИЗ", "Браслет", "Маяки" };

/* Пункты меню «Настройка» (LCD_SubMenuSetting): порядок строк = порядок
   text_labels[] (ROLLER_*). Сейчас реализованы два пункта - «Дата» и «Время»
   (SCREEN_SETTING_DATE -> LCD_Data, SCREEN_SETTING_TIME -> LCD_Time); текущие
   значения выводятся в ui_LabelRight. Новые пункты добавляются сюда, число
   строк публикуется в lcd_sys.total_setting_rows. */
static const uint16_t setting_items[] = {
    (uint16_t)ROLLER_DATA,      /* «Дата»  - настройка через LCD_Data         */
    (uint16_t)ROLLER_TIME,      /* «Время» - настройка через LCD_Time         */
    (uint16_t)ROLLER_LANGUAGE,  /* «Язык»  - выбор через LCD_Language         */
};

/* Названия языков (индекс = APPLICATIONLANGUAGE: 0 RUS, 1 EN) - ОДНО место
   для LCD_Language и правого лейбла списка настроек. */
static const char * const lang_names[2] = { "Русский", "Английский" };

const char* const lora_status_keys[8] = {
    "Группа", "Назад", "Группа SOS", "", "Зона", "SOS", "", ""
};

//===========================================================================================================================
/* Инициализация глобального контекста структур */
ui_visibility_state_t ui_next_state;
lcd_error_context_t   lcd_err;
lcd_system_state_t    lcd_sys = { .last_lang = 255, .rotation = 0, .rotation_old = 0, .total_info_pages = 1, .total_device_rows = 1, .device_win_start = 0, .total_setting_rows = 1, .total_chat_pages = 1 };
lcd_battery_anim_t    lcd_bat = { .charge_count = 0, .charge_flag = 0 };

static lv_obj_t *my_screens = NULL;

//===========================================================================================================================
typedef struct {
	uint8_t      full_width;
	uint8_t      img_visible;
	uint8_t      val_visible;
	uint8_t      name_visible;
	uint8_t      units_visible;
	int16_t      img_x,   img_y;    lv_align_t img_align;
	int16_t      val_x,   val_y;    lv_align_t val_align;
	int16_t      name_x,  name_y;   lv_align_t name_align;
	int16_t      units_x, units_y;  lv_align_t units_align;
	const lv_font_t * val_font;     /* Фиксированный шрифт для значения (заменяет автоподбор) */
	const lv_font_t * name_font;
	const lv_font_t * units_font;
	uint8_t      val_color2;
	uint8_t      name_line;         /* 1 = одна строка (прокрутка), 0 = перенос строк   */
	uint8_t      name_fixed_width;  /* 1 = ширина во всю панель (текст у левого края)   */
	const void  *img_src;
} meas_layout_t;

static const meas_layout_t meas_layout[MEAS_MODE_END] = {
	[MEAS_NONE] = { .val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21 },

	[MEAS_DEFAULT] = {
		.img_visible = 1, .val_visible = 1, .name_visible = 1, .units_visible = 1,
		.img_x = 55, .img_y = -5, .img_align = LV_ALIGN_TOP_MID,
		.val_x = 0, .val_y = 30, .val_align = LV_ALIGN_CENTER,
		.name_x = 25, .name_y = 0, .name_align = LV_ALIGN_TOP_MID,
		.units_x = 50, .units_y = 25, .units_align = LV_ALIGN_TOP_MID,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21
	},
	[MEAS_TEMP] = {
		.img_visible = 1, .val_visible = 1, .name_visible = 1, .units_visible = 1,
		.img_x = 55, .img_y = -5, .img_align = LV_ALIGN_TOP_MID,
		.val_x = 0, .val_y = 30, .val_align = LV_ALIGN_CENTER,
		.name_x = 35, .name_y = 0, .name_align = LV_ALIGN_TOP_MID,
		.units_x = 50, .units_y = 25, .units_align = LV_ALIGN_TOP_MID,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		.img_src = &ui_img_imagemenu_temp_png
	},
	[MEAS_HUM] = {
		.img_visible = 1, .val_visible = 1, .name_visible = 1, .units_visible = 1,
		.img_x = 55, .img_y = -5, .img_align = LV_ALIGN_TOP_MID,
		.val_x = 0, .val_y = 30, .val_align = LV_ALIGN_CENTER,
		.name_x = 35, .name_y = 0, .name_align = LV_ALIGN_TOP_MID,
		.units_x = 50, .units_y = 25, .units_align = LV_ALIGN_TOP_MID,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		.img_src = &ui_img_imagemenu_humidity_png
	},
	[MEAS_PRESS] = {
		.img_visible = 1, .val_visible = 1, .name_visible = 1, .units_visible = 1,
		.img_x = 55, .img_y = -5, .img_align = LV_ALIGN_TOP_MID,
		.val_x = 0, .val_y = 30, .val_align = LV_ALIGN_CENTER,
		.name_x = 25, .name_y = 0, .name_align = LV_ALIGN_TOP_MID,
		.units_x = 50, .units_y = 25, .units_align = LV_ALIGN_TOP_MID,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		.img_src = &ui_img_imagemenu_pressure_png
	},
	[MEAS_COORD] = {
		.full_width = 1, .name_visible = 1, .units_visible = 1,
		.name_x = 0, .name_y = 15, .name_align = LV_ALIGN_TOP_MID,
		.units_x = 0, .units_y = 60, .units_align = LV_ALIGN_TOP_MID,
		.val_font = &ui_font_number85, .name_font = &ui_font_number36, .units_font = &ui_font_number36
	},
	[MEAS_AQI] = {
		.val_visible = 1, .name_visible = 1,
		.val_x = 0, .val_y = 30, .val_align = LV_ALIGN_CENTER,
		.name_x = 45, .name_y = 0, .name_align = LV_ALIGN_TOP_MID,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		.val_color2 = 1
	},
	[MEAS_HEART] = {
		.full_width = 1, .img_visible = 1, .val_visible = 1, .name_visible = 1,
		.img_x = 130, .img_y = 0, .img_align = LV_ALIGN_TOP_MID,
		.val_x = 0, .val_y = 0, .val_align = LV_ALIGN_CENTER,
		.name_x = 115, .name_y = 25, .name_align = LV_ALIGN_TOP_MID,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		.img_src = &ui_img_imagemenu_heart_png
	},
#if CONFIG_G4
	[MEAS_VOICE] = {
		.img_visible = 1, .img_x = 0, .img_y = 0, .img_align = LV_ALIGN_CENTER,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		.img_src = &ui_img_imagemenu_voice_png
	},
#else
	[MEAS_VOICE] = { .val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21 },
#endif
	[MEAS_CHAT] = {
		.img_visible = 1, .img_x = 0, .img_y = 0, .img_align = LV_ALIGN_CENTER,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		.img_src = &ui_img_imagemenu_chat_png
	},
	[MEAS_RSSI] = {
		.img_visible = 1, .val_visible = 1, .name_visible = 1,
		.img_x = 55, .img_y = -5, .img_align = LV_ALIGN_TOP_MID,
		.val_x = 0, .val_y = 30, .val_align = LV_ALIGN_CENTER,
		.name_x = -40, .name_y = 10, .name_align = LV_ALIGN_TOP_MID,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		.img_src = &ui_img_imagemenu_ltebig_png
	},
	[MEAS_SAT] = {
		.img_visible = 1, .val_visible = 1,
		.img_x = 55, .img_y = -5, .img_align = LV_ALIGN_TOP_MID,
		.val_x = 0, .val_y = 30, .val_align = LV_ALIGN_CENTER,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		.img_src = &ui_img_imagemenu_satellite_png
	},
	[MEAS_ERR] = {
		.full_width = 1, .name_visible = 1,
		.name_x = 0, .name_y = 15, .name_align = LV_ALIGN_TOP_MID,
		.val_font = &ui_font_number85, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		/* name_line = 0 -> LV_LABEL_LONG_WRAP: страница ошибок выводится
		   несколькими строками (ERRORS_PER_PAGE), а не бегущей строкой.
		   name_fixed_width = 1 -> ширина во всю панель, текст у левого края
		   (как было в однострочном режиме). */
		.name_line = 0, .name_fixed_width = 1, .img_src = NULL
	},
	[MEAS_ST_LORA] = {
		.full_width = 1, .val_visible = 1,
		.val_x = 0, .val_y = 30, .val_align = LV_ALIGN_CENTER,
		.val_font = &ui_font_number36, .name_font = &ui_font_number21, .units_font = &ui_font_number21,
		.name_line = 1, .img_src = NULL
	},
};

//------------------------------------------------------------------------------
/* Объекты панели. Храним указатели НА ПЕРЕМЕННЫЕ SquareLine (ui_PanelMeasure и
   т.д.), а не их значения: ui_ScreenMeasurements_screen_init() перезаписывает
   их при создании экрана, а ui_ScreenMeasurements_screen_destroy() (зовётся из
   scr_unloaded_delete_cb при уходе с экрана) - обнуляет. Поэтому разыменовываем
   перед каждым использованием и проверяем NULL. */
typedef struct
{
	lv_obj_t ** panel;
	lv_obj_t ** img;
	lv_obj_t ** val;
	lv_obj_t ** name;
	lv_obj_t ** units;
} meas_panel_t;

static const meas_panel_t meas_panel[2] =
{
	{ &ui_PanelMeasure,  &ui_ImageMeas,  &ui_LabelMeas,  &ui_LabelMeasName,  &ui_LabelMeasUnits  },
	{ &ui_PanelMeasure1, &ui_ImageMeas1, &ui_LabelMeas1, &ui_LabelMeasName1, &ui_LabelMeasUnits1 },
};

/* Упаковка кэша разметки в структуру */
typedef struct {
	uint8_t mode[2];
	lv_obj_t *pnl[2];
	char value[2][MEAS_VALUE_SZ];
} meas_cache_context_t;
static meas_cache_context_t m_cache = {
		.mode = { (uint8_t)MEAS_MODE_END, (uint8_t)MEAS_MODE_END },
		.pnl = { NULL, NULL },
		.value = { {0}, {0} }
};

/* Страницы экрана измерений: state_menu (0..VECTOR_MEASURE_PAGES-1) -> режим
   левой и правой панелей; MEAS_NONE = панель скрыта (её место занял режим с
   full_width). Порядок страниц и состав панелей - по макету автора:
   «Индекс» (AQI|T, H|P), «Координаты», «Спутники и RSSI», «Пульс»,
   «Сообщения».
   Страницы 5 и 6 - это ОДНА страница «Сообщения» (голосовые | чат): они
   отличаются ТОЛЬКО подсветкой панелей (см. LCD_MeasureScreen) - это выбор
   пункта меню 5/6, куда пойдёт LONG Button3: 5 -> SCREEN_VOICE_MESSAGE,
   6 -> SCREEN_TEXT_MESSAGE (ветки в menu_navigate, скролл 0..6).
   MEAS_ERR в таблицу страниц НЕ входит (решение автора): пока есть ошибки
   (error_queue_count != 0), LCD_MeasureScreen() сам чередует текущую страницу
   со строкой ошибки - по TIME_RTC_DISP_FLASHING_ERR (3 с) на каждую, таймер
   TIMER_RTC_DISP_FLASHING_ERR. Номер страницы при этом не меняется, поэтому
   после исчезновения ошибок показ продолжается с той же страницы.        */
static const uint8_t meas_pages[VECTOR_MEASURE_PAGES][2] =
{
	{ (uint8_t)MEAS_AQI,   (uint8_t)MEAS_TEMP  },   /* 0 AQI (зелёный) | температура */
	{ (uint8_t)MEAS_HUM,   (uint8_t)MEAS_PRESS },   /* 1 влажность     | давление    */
	{ (uint8_t)MEAS_COORD, (uint8_t)MEAS_NONE  },   /* 2 координаты (весь экран)     */
	{ (uint8_t)MEAS_RSSI,  (uint8_t)MEAS_SAT   },   /* 3 RSSI          | спутники    */
	{ (uint8_t)MEAS_HEART, (uint8_t)MEAS_NONE  },   /* 4 пульс (весь экран)          */
	{ (uint8_t)MEAS_VOICE, (uint8_t)MEAS_CHAT  },   /* 5 сообщения: выбраны голосовые */
	{ (uint8_t)MEAS_VOICE, (uint8_t)MEAS_CHAT  },   /* 6 сообщения: выбран чат        */
	{ (uint8_t)MEAS_ERR,   (uint8_t)MEAS_NONE  },  	/* 7 Ошибки        */
};
typedef char meas_pages_assert[(sizeof(meas_pages) / sizeof(meas_pages[0]) == (size_t)VECTOR_MEASURE_PAGES) ? 1 : -1];
//------------------------------------------------------------------------------
/* Прототипы внутренних помощников слоя индикации.
   ЧАСТЬ ИЗ НИХ ПОКА НЕ ВЫЗЫВАЕТСЯ - заготовка под экраны, которых ещё нет
   (ширина метки, кнопки панели ввода): ui_set_obj_width,
   ui_update_input_panel_head_button. Их определения помечены
   __attribute__((unused)) - иначе -Wall даёт -Wunused-function. Из сборки они
   НЕ вырезаются (атрибут только глушит предупреждение): первый же вызов
   включает помощник в работу, снимать атрибут для этого не нужно.
   ui_set_img_src / ui_set_obj_font / ui_set_label_long_mode /
   ui_menu_item_set_recolor из этого списка убраны: их зовёт экран измерений
   (LCD_Measure / подсветка выбора «Сообщения»), атрибут unused снят.     */
static void LCD_Refresh_Language(uint8_t new_lang);
static void ui_set_label_text(lv_obj_t * obj, const char * text);
static void ui_set_obj_size(lv_obj_t * obj, int32_t w, int32_t h);
static void ui_set_obj_pos(lv_obj_t * obj, int32_t x, int32_t y);
static void ui_set_label_selection(lv_obj_t * obj, int32_t start, int32_t end);
static void ui_set_obj_align(lv_obj_t * obj, lv_align_t align);
static void ui_set_img_src(lv_obj_t * obj, const void * src);
static void ui_set_obj_bg_color(lv_obj_t * obj, lv_color_t color, lv_style_selector_t selector);
static void ui_set_obj_text_color(lv_obj_t * obj, lv_color_t color, lv_style_selector_t selector);
static void ui_set_obj_bg_opa(lv_obj_t * obj, lv_opa_t opa, lv_style_selector_t selector);
static void ui_set_obj_font(lv_obj_t * obj, const lv_font_t * font, lv_style_selector_t selector);
static void ui_set_obj_width(lv_obj_t * obj, int32_t w);
static void ui_set_bar_value(lv_obj_t * obj, int32_t val, lv_anim_enable_t anim);
static void ui_set_label_long_mode(lv_obj_t * obj, lv_label_long_mode_t mode);
static void ui_set_obj_image_recolor(lv_obj_t * obj, lv_color_t color, lv_style_selector_t selector);
static void ui_set_obj_image_recolor_opa(lv_obj_t * obj, lv_opa_t opa, lv_style_selector_t selector);
//------------------------------------------------------------------------------
static void ui_menu_item_set_focus(lv_obj_t * obj_text, lv_obj_t * obj_panel, bool is_selected, bool is_transparent);
static void ui_menu_item_set_recolor(lv_obj_t * obj_img, bool is_recolor_on);
static void ui_update_input_panel_head_enter(const char * text, int8_t rank, int8_t blink_idx, uint8_t ok_idx, uint8_t back_idx, uint16_t enter);

static void LCD_Fill_Info_Page(lv_obj_t *left_obj, lv_obj_t *right_obj, const char **labels, const char **values, uint8_t start_idx, uint8_t count_on_page);
//===========================================================================================================================
// Статические вспомогательные функции (не видны извне)
static void LCD_ClearErrorQueue(void);
static void LCD_FormatErrorText(char *out_buf, uint8_t buf_size, const error_queue_item_t *item, SNS_CFG *pSnsCfg);
static void LCD_FormatErrorPage(SNS_CFG *pSnsCfg);
static uint32_t LCD_CalculateErrorHash(SNS_CFG *pSnsCfg);
static void meas_reset_cache(void);   /* экран измерений пересоздан - геометрию выставить заново */
//===========================================================================================================================
static void ui_menu_item_set_focus(lv_obj_t * obj_text, lv_obj_t * obj_panel, bool is_selected, bool is_transparent)
{
    if (obj_panel == NULL) return;

    // Состояния-флаги:
    // LV_STATE_USER_1 — флаг "инициализация пройдена"
    // LV_STATE_CHECKED — флаг "был выбран в прошлый раз"

    bool is_initialized = lv_obj_has_state(obj_panel, LV_STATE_USER_1);
    bool last_selected  = lv_obj_has_state(obj_panel, LV_STATE_CHECKED);

    // Если уже инициализировано И состояние выбора не изменилось — ВЫХОДИМ
    if (is_initialized && (last_selected == is_selected)) {
        // Исключение для роллера (если нужно обновлять его чаще)
        if (obj_text == NULL || !lv_obj_check_type(obj_text, &lv_roller_class)) {
            return;
        }
    }

    // --- ОБНОВЛЯЕМ СОСТОЯНИЕ ---

    // Помечаем, что инициализация выполнена
    if (!is_initialized) lv_obj_add_state(obj_panel, LV_STATE_USER_1);

    // Запоминаем текущий выбор
    if (is_selected) lv_obj_add_state(obj_panel, LV_STATE_CHECKED);
    else lv_obj_clear_state(obj_panel, LV_STATE_CHECKED);

    uint8_t color_idx = is_selected ? 0 : 1;
    lv_color_t text_col  = lv_color_hex(color_text[color_idx]);
    lv_color_t bg_col   = lv_color_hex(color_background[color_idx]);

    lv_obj_remove_local_style_prop(obj_panel, LV_STYLE_BG_COLOR, LV_PART_MAIN);
	lv_obj_remove_local_style_prop(obj_panel, LV_STYLE_BG_OPA, LV_PART_MAIN);
	lv_obj_remove_local_style_prop(obj_panel, LV_STYLE_BG_GRAD_DIR, LV_PART_MAIN);

    // Красим текст/выбранную часть роллера
	if(obj_text != NULL) {
		if(lv_obj_check_type(obj_text, &lv_roller_class)) {
			// РОЛЛЕР: красим только выделенную часть
			ui_set_obj_text_color(obj_text, text_col , LV_PART_SELECTED);
		}
		else {
			// ЛЕЙБЛ: красим основную часть (LV_PART_MAIN)
			ui_set_obj_text_color(obj_text, text_col , LV_PART_MAIN);
		}
	}
    // Красим фон панели
//    ui_set_obj_bg_color(obj_panel, lv_color_hex(color_background[color_idx]), LV_PART_MAIN | LV_STATE_DEFAULT);

    // 2. Логика горизонтального градиента
    if(is_selected) {
        // Начальный цвет (слева) - ваш основной синий 0x215CA2
    	ui_set_obj_bg_opa(obj_panel, LV_OPA_COVER, LV_PART_MAIN);
    	// Конечный цвет (справа) - оттенок синего (делаем чуть светлее)
    	ui_set_obj_bg_color(obj_panel, lv_color_hex(0x347CD0), LV_PART_MAIN);

    	lv_obj_set_style_bg_grad_color(obj_panel, bg_col, LV_PART_MAIN);
        // Направление: Горизонтальное (слева направо)
        lv_obj_set_style_bg_grad_dir(obj_panel, LV_GRAD_DIR_HOR, LV_PART_MAIN);
        // Настройка точки перехода (50%):
        // LVGL использует шкалу 0-255. 128 - это ровно 50% ширины.
        lv_obj_set_style_bg_main_stop(obj_panel, 0, LV_PART_MAIN);     // Начало основного цвета
        lv_obj_set_style_bg_grad_stop(obj_panel, 255, LV_PART_MAIN);   // Конец перехода на 50% ширины
    }
    else {
    	lv_obj_set_style_bg_grad_dir(obj_panel, LV_GRAD_DIR_NONE, LV_PART_MAIN);
    	ui_set_obj_bg_color(obj_panel, bg_col, LV_PART_MAIN);
    	ui_set_obj_bg_opa(obj_panel, is_transparent ? LV_OPA_TRANSP : LV_OPA_COVER, LV_PART_MAIN);
    }
}

static void ui_menu_item_set_recolor(lv_obj_t * obj_img, bool is_recolor_on)
{
    if (obj_img == NULL) return;

    if (!lv_obj_check_type(obj_img, &lv_image_class)) return;
    lv_color_t text_col  = lv_color_hex(color_text[0]);
    if (is_recolor_on) {
        // Включаем перекрашивание: задаем цвет и полную заливку этим цветом
    	ui_set_obj_image_recolor(obj_img, text_col, LV_PART_MAIN);
    	ui_set_obj_image_recolor_opa(obj_img, LV_OPA_COVER, LV_PART_MAIN);
    } else {
        // Выключаем перекрашивание: сбрасываем интенсивность в 0 (прозрачно)
    	ui_set_obj_image_recolor_opa(obj_img, LV_OPA_TRANSP, LV_PART_MAIN);
    }
}

//===========================================================================================================================
/* Окно ввода (ROLLER_*) -> набор кнопок btn_table (ROLLER_HEAD_*): имена кнопок
   задаются таблицей, а не литералами в коде окна. */
static uint8_t enter_btn_set(uint16_t enter)
{
    switch (enter)
    {
    case ROLLER_DATATIME:
    case ROLLER_TIME:
    case ROLLER_DATA:
    case ROLLER_LANGUAGE: return (uint8_t)ROLLER_HEAD_SAVE;
    case ROLLER_PASSWORD: return (uint8_t)ROLLER_HEAD_NEXT;
    default:              return (uint8_t)ROLLER_HEAD_END;
    }
}

static void ui_update_input_panel_head_enter(const char * text, int8_t rank, int8_t blink_idx, uint8_t ok_idx, uint8_t back_idx, uint16_t enter)
{
    // 1. Установка текста в лейбл (вернуть крупный шрифт: окно MAC ставит 21)
    ui_set_label_text(ui_LabelSetEnter, text);
    ui_set_obj_font(ui_LabelSetEnter, &ui_font_number36, LV_PART_MAIN);

    // 2. Управление эффектом мигания (Selection)
    if (enter == (uint16_t)ROLLER_LANGUAGE) {
    	/* Окно языка: подсветка ВСЕГО текста (не разряда) - перекраска
    	   лейбла по выбранной позиции (0 - язык, 1/2 - кнопки ниже). */
    	ui_menu_item_set_focus(ui_LabelSetEnter, ui_LabelSetEnter, (rank == 0), false);
    }
    else if (blink_idx >= 0) {
    	ui_menu_item_set_focus(ui_LabelSetEnter, ui_LabelSetEnter, false, false);
    	ui_set_label_selection(ui_LabelSetEnter, blink_idx, blink_idx + 1);

        // Стили выделения (белый текст на прозрачном фоне)
    	ui_set_obj_text_color(ui_LabelSetEnter, lv_color_hex(color_text[0]), LV_PART_SELECTED);
    	ui_set_obj_bg_color(ui_LabelSetEnter, lv_color_hex(color_background[0]), LV_PART_SELECTED);
    	ui_set_obj_bg_opa(ui_LabelSetEnter, LV_OPA_TRANSP, LV_PART_SELECTED);
    } else {
    	ui_menu_item_set_focus(ui_LabelSetEnter, ui_LabelSetEnter, false, false);
    	// Выключаем выделение, если индекс отрицательный
    	ui_set_label_selection(ui_LabelSetEnter, LV_LABEL_TEXT_SELECTION_OFF, LV_LABEL_TEXT_SELECTION_OFF);
    }

    // 3. Подсветка кнопок управления
    // Состояние 0 - активно (инверсия), 1 - обычно
    uint8_t ok_st   = (rank == ok_idx)   ? 1 : 0;
    uint8_t back_st = (rank == back_idx) ? 1 : 0;

    ui_menu_item_set_focus(ui_LabelOk, ui_LabelOk, ok_st, false);
    ui_menu_item_set_focus(ui_LabelBack, ui_LabelBack, back_st, false);

    // 4. Глобальные настройки панели
    ui_set_label_text(ui_LabelHeadEnter, _(text_labels[enter]));
    /* Имена кнопок - из btn_table по типу окна (для даты/времени -
       «Сохранить»/«Отмена»). */
    {
        uint8_t bs = enter_btn_set(enter);
        if (bs < (uint8_t)ROLLER_HEAD_END)
        {
            ui_set_label_text(ui_LabelOk,   _(btn_table[bs].ok_key));
            ui_set_label_text(ui_LabelBack, _(btn_table[bs].back_key));
        }
    }
    ui_set_obj_hidden(ui_LabelOk,   false);
    ui_set_obj_hidden(ui_LabelBack, false);

    ui_next_state.head_enter = false;
}

/* Панель ввода окна подтверждения MAC (SCREEN_CONNECT_DEVICE_MAC): без
   мигания разряда (blink_idx не нужен) - в ui_LabelSetEnter готовый MAC,
   кнопки «Новый» (Ok) и «Назад» (Back), заголовок «MAC адресс».
   rank: 0 = выбрана «Новый», 1 = выбрана «Назад».
   КОНТЕКСТ: поток LVGL Task (Menu_Draw -> LCD_MacInput). */
static void ui_update_input_panel_mac(const char *mac, uint8_t rank)
{
    ui_set_label_text(ui_LabelSetEnter, mac);
    /* Мигания нет - снимаем выделение разряда (могло остаться от другого окна). */
    ui_set_label_selection(ui_LabelSetEnter, LV_LABEL_TEXT_SELECTION_OFF, LV_LABEL_TEXT_SELECTION_OFF);

    /* Тексты кнопок - из btn_table (набор ROLLER_HEAD_NEW). */
    ui_set_label_text(ui_LabelOk,   _(btn_table[ROLLER_HEAD_NEW].ok_key));
    ui_set_label_text(ui_LabelBack, _(btn_table[ROLLER_HEAD_NEW].back_key));
    ui_menu_item_set_focus(ui_LabelOk,   ui_LabelOk,   (rank == 0u), false);
    ui_menu_item_set_focus(ui_LabelBack, ui_LabelBack, (rank == 1u), false);
    ui_set_obj_hidden(ui_LabelOk,   false);
    ui_set_obj_hidden(ui_LabelBack, false);

    ui_set_label_text(ui_LabelHeadEnter, _("MAC адресс"));
    /* MAC-адрес шрифтом 36 в поле не помещается - уменьшаем до 21. Общие
       ui_update_input_panel_head_enter/LCD_CountdownSetTimer вернут 36. */
    ui_set_obj_font(ui_LabelSetEnter, &ui_font_number21, LV_PART_MAIN);
    ui_next_state.head_enter = false;
}

static __attribute__((unused)) void ui_update_input_panel_head_button(uint16_t enter)
{
    // Защита от выхода за пределы массива
    if (enter >= ROLLER_HEAD_END) return;

    const ui_button_cfg_t *cfg = &btn_table[enter];

    // 1. Текст с переводом
    ui_set_label_text(ui_LabelOk, _(cfg->ok_key));
    ui_set_label_text(ui_LabelBack, _(cfg->back_key));

    // 2. Геометрия
    ui_set_obj_size(ui_LabelOk, cfg->width, 44);
    ui_set_obj_size(ui_LabelBack, cfg->width, 44);

    // 3. Выравнивание и позиция
    ui_set_obj_align(ui_LabelOk, cfg->align_ok);
    ui_set_obj_align(ui_LabelBack, cfg->align_back);

    ui_set_obj_pos(ui_LabelOk, cfg->ok_x, cfg->ok_y);
    ui_set_obj_pos(ui_LabelBack, cfg->back_x, cfg->back_y);
}

//===========================================================================================================================
// Заполнение двух колонок:
// left_lbl  -> ВСЕ названия текущей страницы (с start_idx по start_idx + count_on_page)
// right_lbl -> ВСЕ значения текущей страницы (с start_idx по start_idx + count_on_page)
// Строки синхронизированы: i-я строка слева соответствует i-й строке справа.
//===========================================================================================================================
static char buf_left[400];  // Буфер побольше, чтобы влезло 9 длинных названий
static char buf_right[400]; // Буфер побольше для значений
static void LCD_Fill_Info_Page(lv_obj_t *left_lbl, lv_obj_t *right_lbl,
                               const char **labels, const char **values,
                               uint8_t start_idx, uint8_t count_on_page)
{
    if (!left_lbl || !right_lbl || count_on_page == 0) {
        ui_set_label_text(left_lbl, "");
        ui_set_label_text(right_lbl, "");
        return;
    }


    uint16_t pos_l = 0;
    uint16_t pos_r = 0;

    // Проходим по ВСЕМ строкам текущей страницы (от 0 до count_on_page)
    for (uint8_t i = 0; i < count_on_page; i++) {
        uint8_t idx = start_idx + i; // Глобальный индекс в массиве

        // Добавляем перенос строки перед каждой строкой, кроме первой
        if (i > 0) {
            buf_left[pos_l++] = '\n';
            buf_right[pos_r++] = '\n';
        }

        // Копируем название в левый буфер
        int written_l = snprintf(&buf_left[pos_l], sizeof(buf_left) - pos_l, "%s", labels[idx]);
        if (written_l > 0) pos_l += written_l;

        // Копируем значение в правый буфер
        int written_r = snprintf(&buf_right[pos_r], sizeof(buf_right) - pos_r, "%s", values[idx]);
        if (written_r > 0) pos_r += written_r;
    }

    // Завершаем строки нулем
    buf_left[pos_l] = '\0';
    buf_right[pos_r] = '\0';

    // Устанавливаем текст в виджеты
    ui_set_label_text(left_lbl, buf_left);
    ui_set_label_text(right_lbl, buf_right);

    ui_set_obj_hidden(left_lbl, false);
    ui_set_obj_hidden(right_lbl, false);
}

//===========================================================================================================================
// Очистка очереди ошибок
static void LCD_ClearErrorQueue(void)
{
	memset(lcd_err.queue, 0, sizeof(lcd_err.queue));
	lcd_err.count = 0;
	lcd_err.display_index = 0;
}

//===========================================================================================================================
// Генерация текста ошибки по метаданным (используем _() для перевода)
static void LCD_FormatErrorText(char *out_buf, uint8_t buf_size,
                                const error_queue_item_t *item, SNS_CFG *pSnsCfg)
{
    out_buf[0] = '\0';

    if (item->category == 1) {
        /* Системная ошибка: error_bit = номер бита Config_common.StateErr
           (enum ST_COMMON_ERR), имя берём из Alert_vector.c. Пустое имя =
           бит в enum не назван (бит 9 маски ERROR_MASK_ST_2) - строку не
           показываем (в очередь такие биты тоже не попадают, см. ниже).     */
        const char *nm = Alert_SysErrName(item->error_bit);
        if (nm[0] != '\0') {
            snprintf(out_buf, buf_size, "%s", _(nm));
        }
    }
    else if (item->category == 2) {
        // LORA статус
        if ((item->error_bit < 8) && (lora_status_keys[item->error_bit][0] != '\0')) {
            snprintf(out_buf, buf_size, "LORA: %s", _(lora_status_keys[item->error_bit]));
        }
    }
    else if (item->category == 3) {
        /* СТАТУСЫ/ТРЕВОГИ (Alert_vector): «ОСТОРОЖНО! ГАЗ!», «ВСЕМ НА ВЫХОД»,
           «Неподвижность», «Нет ГА/СИЗ/браслета», «Сообщение». Имя статуса -
           ключ i18n (RU-литерал из таблицы s_desc), переводим через _().
           Газовая тревога показывает ID трекера-источника (требование автора
           п.4: на дисплее виден ID сотрудника, у которого сработал ГА);
           «ID» - аббревиатура, одинаковая в обоих языках, без перевода.
           ТЕКСТОВОЕ СООБЩЕНИЕ сервера в очереди ошибок показываем ТОЛЬКО именем
           статуса («Текстовое сообщение»), БЕЗ текста: сам текст читается
           ТОЛЬКО в окне чата (требование автора).                          */
        alert_id_t id = (alert_id_t)item->error_bit;
        if ((id > ALERT_NONE) && (id < ALERT_ID_COUNT) && (Alert_IsActive(id) != 0u)) {
            if (id == ALERT_GAS_ALARM) {
                uint16_t src = Alert_Param(id);
                if (src != 0u) {
                    /* %u для snprintf - unsigned int (uint32_t в этом
                       тулчейне = unsigned long, GCC дал бы -Wformat).     */
                    snprintf(out_buf, buf_size, "%s ID %u", _(Alert_Name(id)),
                             (unsigned int)src);
                } else {
                    snprintf(out_buf, buf_size, "%s", _(Alert_Name(id)));
                }
            } else {
                /* Прочие статусы, в т.ч. ALERT_MESSAGE «Текстовое сообщение»:
                   только имя статуса - ТЕКСТ сообщения в очереди ошибок НЕ
                   показываем (читается в окне чата).                         */
                snprintf(out_buf, buf_size, "%s", _(Alert_Name(id)));
            }
        }
    }
}

//===========================================================================================================================
// Формирование текста СТРАНИЦЫ ошибок: до ERRORS_PER_PAGE подряд идущих ошибок
// очереди, начиная с lcd_err.display_index, каждая с новой строки. Ошибки без
// имени (пустая строка) пропускаются. Результат - lcd_err.current_text.
// КОНТЕКСТ: поток LVGL Task (вызов из LCD_UpdateErrorDisplay).
//===========================================================================================================================
static void LCD_FormatErrorPage(SNS_CFG *pSnsCfg)
{
	char tmp[64];          /* одна ошибка (без разделителя строк) */
	uint16_t pos = 0u;

	lcd_err.current_text[0] = '\0';

	for (uint8_t k = 0u; k < (uint8_t)ERRORS_PER_PAGE; k++)
	{
		uint8_t idx = (uint8_t)(lcd_err.display_index + k);
		uint16_t full, room, len;

		if (idx >= lcd_err.count) { break; }   /* страница кончилась */

		LCD_FormatErrorText(tmp, (uint8_t)sizeof(tmp), &lcd_err.queue[idx], pSnsCfg);
		if (tmp[0] == '\0') { continue; }       /* нет имени - строку не показываем */

		/* Разделитель строк перед каждой ошибкой, кроме первой. */
		if (pos != 0u)
		{
			if ((pos + 1u) >= sizeof(lcd_err.current_text)) { break; }
			lcd_err.current_text[pos++] = '\n';
		}

		/* Копируем строку, оставляя место под завершающий '\0'. */
		full = (uint16_t)strlen(tmp);
		room = (uint16_t)(sizeof(lcd_err.current_text) - 1u - pos);
		len  = (full > room) ? room : full;
		memcpy(&lcd_err.current_text[pos], tmp, len);
		pos = (uint16_t)(pos + len);
		lcd_err.current_text[pos] = '\0';

		if (len < full) { break; }   /* буфер полон - дальше не влезет */
	}
}

//===========================================================================================================================
// Хэш-функция для отслеживания изменений в ошибках
static uint32_t LCD_CalculateErrorHash(SNS_CFG *pSnsCfg)
{
    // Статические переменные хранят предыдущее состояние между вызовами
//    static uint32_t prev_chan_err[COUNT_CHAN] = {0};
    static uint32_t prev_sys_err = 0;
    uint8_t changed = 0;

    // 1. Проверяем каждый канал отдельно
//    for(uint8_t ch = 0; ch < COUNT_CHAN; ch++) {
//        uint32_t curr = pSnsCfg->Sensor[ch].StateErr & ERROR_MASK_ST_1;
//
//        // Сравниваем с предыдущим значением ЭТОГО канала
//        if(curr != prev_chan_err[ch]) {
//            changed = 1;
//            prev_chan_err[ch] = curr;  // Обновляем сохранённое значение
//        }
//    }

    // 2. Проверяем системные ошибки
    uint32_t curr_sys = pSnsCfg->Config_common.StateErr & ERROR_MASK_ST_2;
    if(curr_sys != prev_sys_err) {
        changed = 1;
        prev_sys_err = curr_sys;
    }

    // 3. Проверяем LORA
    #if CONFIG_LORA
    static uint8_t prev_lora = 0;
    uint8_t curr_lora = Lora_GetControlLora() & 0xFF;
    if(curr_lora != prev_lora) {
        changed = 1;
        prev_lora = curr_lora;
    }
    #endif

    /* 4. Статусы/тревоги (Alert_vector): маска активных статусов (биты 1..9 по
          alert_id_t, ALERT_ID_COUNT = 10) + параметр газовой тревоги в старших
          разрядах - ID трекера-источника может смениться, пока маска та же.
          Смена конкретного бита ошибки прибора (param у ALERT_DEVICE_ERROR)
          здесь не нужна: её ловит детектор curr_sys (StateErr) выше - биты
          батареи Alert_vector зеркалит туда же.                              */
    {
        static uint32_t prev_alert = 0;
        uint32_t curr_alert = 0;
        for (uint8_t i = 1u; i < (uint8_t)ALERT_ID_COUNT; i++) {
            if (Alert_IsActive((alert_id_t)i) != 0u) {
                curr_alert |= (1u << i);
            }
        }
        curr_alert ^= ((uint32_t)Alert_Param(ALERT_GAS_ALARM) << 16);
        if (curr_alert != prev_alert) {
            changed = 1;
            prev_alert = curr_alert;
        }
    }

    return changed;
}

//===========================================================================================================================
// Построение очереди ошибок
void LCD_BuildErrorQueue(SNS_CFG *pSnsCfg)
{
    LCD_ClearErrorQueue();

    /* 1. Статусы/тревоги (Alert_vector) - ПЕРЕД системными ошибками: порядок в
          очереди задаёт порядок показа в строке, а угроза жизни (газ,
          эвакуация) и неподвижность важнее «Ошибка МЕМ». Перебор по alert_id_t
          = по приоритету модуля (GAS_ALARM -> MESSAGE).                       */
    for (uint8_t id = 1u; id < (uint8_t)ALERT_ID_COUNT; id++) {
        /* Ошибки прибора и батарею ЗДЕСЬ не показываем: они видны в категории 1
           (Alert_vector зеркалит биты CRITICAL_LOW_BATTERY / CRITICAL_BATTERY
           и биты модулей в Config_common.StateErr), иначе одна неисправность
           попала бы в очередь дважды - «Ошибка прибора» и «Ошибка ТЕМП».     */
        if ((id == (uint8_t)ALERT_DEVICE_ERROR) || (id == (uint8_t)ALERT_BATTERY_LOW) ||
            (id == (uint8_t)ALERT_BATTERY_CRIT)) {
            continue;
        }
        if ((Alert_IsActive((alert_id_t)id) != 0u) && (lcd_err.count < MAX_ERROR_QUEUE)) {
        	lcd_err.queue[lcd_err.count].channel = 0xFD;
        	lcd_err.queue[lcd_err.count].category = 3;
        	lcd_err.queue[lcd_err.count].error_bit = id;
        	lcd_err.queue[lcd_err.count].key = (3 << 8) | (0xFD << 4) | id;
        	lcd_err.count++;
        }
    }

    // 2. Системные ошибки
    uint32_t sys_err_mask = pSnsCfg->Config_common.StateErr & ERROR_MASK_ST_2;
    for (uint8_t bit = 0; bit < 12; bit++) {
        /* Биты без имени в enum ST_COMMON_ERR (бит 9) в очередь не берём:
           строка ошибки была бы пустой.                                      */
        if ((TESTBIT(sys_err_mask, bit)) && (Alert_SysErrName(bit)[0] != '\0') &&
            (lcd_err.count < MAX_ERROR_QUEUE)) {
        	lcd_err.queue[lcd_err.count].channel = 0xFF;
        	lcd_err.queue[lcd_err.count].category = 1;
        	lcd_err.queue[lcd_err.count].error_bit = bit;
        	lcd_err.queue[lcd_err.count].key = (1 << 8) | (0xFF << 4) | bit;
        	lcd_err.count++;
        }
    }

    // 3. Статусы LORA (только биты 0, 1, 2, 4, 5)
    #if CONFIG_LORA
    if (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_LORA)) {
        const uint8_t lora_bits[] = {0, 1, 2, 4, 5};

        for (uint8_t i = 0; i < 5; i++) {
            uint8_t bit = lora_bits[i];
            if ((TESTBIT(Lora_GetControlLora(), bit)) && (error_queue_count < MAX_ERROR_QUEUE)) {
                error_queue[error_queue_count].channel = 0xFE;
                error_queue[error_queue_count].category = 2;
                error_queue[error_queue_count].error_bit = bit;
                error_queue[error_queue_count].key = (2 << 8) | (0xFE << 4) | bit;
                error_queue_count++;
            }
        }
    }
    #endif
}

//===========================================================================================================================
// Обновление отображения ошибок
void LCD_UpdateErrorDisplay(SNS_CFG *pSnsCfg, uint8_t state_flashing)
{
	static uint8_t prev_state_flashing = 0;

	uint8_t changed = LCD_CalculateErrorHash(pSnsCfg);

    // Если ошибки изменились — пересобираем очередь, НО сохраняем текущую страницу
    if (changed) {
        // 1. Запоминаем ключ первой ошибки текущей страницы ДО пересборки
        uint16_t saved_key = 0;
        if ((lcd_err.count > 0) && (lcd_err.display_index < lcd_err.count)) {
        	saved_key = lcd_err.queue[lcd_err.display_index].key;
        }

        // 2. Пересобираем очередь
        LCD_BuildErrorQueue(pSnsCfg);

        // 3. Ищем сохранённый ключ и выравниваем индекс на начало страницы
        lcd_err.display_index = 0;  // По умолчанию — первая страница
        if (saved_key != 0) {
            for (uint8_t i = 0; i < lcd_err.count; i++) {
                if (lcd_err.queue[i].key == saved_key) {
                	/* Страница - группа по ERRORS_PER_PAGE ошибок: встаём на её
                	   начало, чтобы показ возобновился той же группой.         */
                	lcd_err.display_index = (uint8_t)((i / ERRORS_PER_PAGE) * ERRORS_PER_PAGE);
                    break;
                }
            }
        }
    }

    if (lcd_err.count > 0) {
        /* Перелистываем СТРАНИЦУ (ERRORS_PER_PAGE ошибок) раз в секунду по фазе
           мигания. Меняем только если ошибок больше одной страницы - иначе
           листать нечего.                                                     */
        if ((state_flashing != prev_state_flashing) &&
            (lcd_err.count > ERRORS_PER_PAGE)) {

        	lcd_err.display_index = (uint8_t)(lcd_err.display_index + ERRORS_PER_PAGE);
            if (lcd_err.display_index >= lcd_err.count) {
            	lcd_err.display_index = 0;
            }
        }
        // Сохраняем состояние для следующего вызова
        prev_state_flashing = state_flashing;

        /* Формируем текст страницы (до ERRORS_PER_PAGE ошибок, каждая с новой
           строки) в lcd_err.current_text; печатает его meas_fill(MEAS_ERR).    */
        LCD_FormatErrorPage(pSnsCfg);
        ui_next_state.info_str = (lcd_err.current_text[0] == '\0');
    }
    else {
//    	lv_label_set_long_mode(ui_LabelInfoStr, LV_LABEL_LONG_CLIP);
        ui_next_state.info_str = true;
    }
}

//===========================================================================================================================
void my_flush_cb(lv_display_t * disp, const lv_area_t * area, uint8_t * px_map)
{
//	while(GET_LCD_SPI_PORT_State() == 1);

	int height = area->y2 - area->y1 + 1;
    int width = area->x2 - area->x1 + 1;

    TFT_FlushBuffer(area->x1, area->y1, width, height, px_map);

//    /* IMPORTANT!!!
//     * Inform the graphics library that you are ready with the flushing */
//    lv_display_flush_ready(disp);
}

//===========================================================================================================================
void ui_lv_init(void)
{
	lv_init();

	/* ИСТОЧНИК ВРЕМЕНИ LVGL - скрытая ошибка, всплыла при переносе ui_lv_init()
	   до потоков (правку применить отдельно от v3_init_order.patch, по
	   согласованию с автором). lv_tick_get() берёт время либо из колбэка
	   lv_tick_set_cb(), либо из sys_time, который увеличивает lv_tick_inc();
	   в проекте не подключено ни то, ни другое -> lv_tick_get() всегда 0,
	   lv_tick_elaps(last_run) = 0 < LV_DEF_REFR_PERIOD (33 мс в lv_conf.h) ->
	   lv_timer_handler() не считает таймер перерисовки созревшим, и кадр не
	   рисуется ВООБЩЕ (панель остаётся с мусором в RAM).
	   HAL_GetTick() - миллисекунды от SysTick, сигнатура uint32_t (void)
	   совпадает с lv_tick_get_cb_t. Альтернатива: lv_tick_inc(1) из
	   Timer_Tick_1ms() (TIM3 1 кГц).
	   КОНТЕКСТ: Measure Task (Vector_Run_Pre_Init, до старта потоков).      */
	lv_tick_set_cb(HAL_GetTick);

	disp = lv_display_create(TFT_WIDTH, TFT_HEIGHT); /* Basic initialization with horizontal and vertical resolution in pixels */
	lv_display_set_flush_cb(disp, my_flush_cb); /* Set a flush callback to draw to the display */
	uint32_t buf_size = BUF_SIZE * lv_color_format_get_size(lv_display_get_color_format(disp));

	lv_display_set_buffers(disp, buf_lcd, buf_lcd2, buf_size, LV_DISPLAY_RENDER_MODE_PARTIAL); /* Set an initialized buffer */
	// 1. Инициализируем пакет переводов
	lv_i18n_init(lv_i18n_language_pack);

	// 2. Устанавливаем нужный язык (как в вашем .yml файле)
	lv_i18n_set_locale("ru-RU");

	ui_init();

	ui_ScreenHeadMain_screen_init();
	lv_obj_set_parent(ui_ImageMirax, lv_layer_top());
	lv_obj_set_parent(ui_BarLoad, lv_layer_top());
	lv_obj_set_parent(ui_PanelHead, lv_layer_top());
	lv_obj_set_parent(ui_PanelHeadEnter, lv_layer_top());
}

//===========================================================================================================================
static void LCD_Refresh_Language(uint8_t new_lang)
{
	if (new_lang != lcd_sys.last_lang) {
		lcd_sys.last_lang = new_lang;
		// 1. Устанавливаем новую локаль в библиотеке lv_i18n
		if(new_lang == RUS) {
			lv_i18n_set_locale("ru-RU");
		} else {
			lv_i18n_set_locale("en-GB");
		}

		ui_ScreenHeadMain_screen_relocalize();

	    // 2. Определяем, какой экран сейчас виден пользователю
		lv_obj_t * act_scr = lv_scr_act();

		// 3. Вызываем перерисовку статических текстов (из SLS)
		if(act_scr == ui_ScreenStart)             ui_ScreenStart_screen_relocalize();
		else if(act_scr == ui_ScreenMeasurements) ui_ScreenMeasurements_screen_relocalize();
		else if(act_scr == ui_ScreenMenu)         ui_ScreenMenu_screen_relocalize();
//		else if(act_scr == ui_ScreenSetting)      ui_ScreenSetting_screen_relocalize();
	}
}

//===========================================================================================================================
void ui_set_obj_hidden(lv_obj_t * obj, bool hide)
{
    if (obj == NULL) return;

    // Сначала проверяем: нужно ли вообще что-то менять?
    bool is_currently_hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);

    if (hide != is_currently_hidden) {
        // Вызываем только если состояние РЕАЛЬНО меняется
        if (hide) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static void ui_set_label_text(lv_obj_t * obj, const char * text)
{
    if (obj == NULL || text == NULL) return;

    // Сравниваем новый текст с тем, что уже записан в объекте
    if (strcmp(lv_label_get_text(obj), text) != 0) {
    	lv_label_set_text(obj, text);
    }
}

static void ui_set_obj_size(lv_obj_t * obj, int32_t w, int32_t h)
{
    if(obj == NULL) return;
    if((lv_obj_get_width(obj) != w) || (lv_obj_get_height(obj) != h)) {
        lv_obj_set_size(obj, w, h);
    }
}

static void ui_set_obj_pos(lv_obj_t * obj, int32_t x, int32_t y)
{
    if(obj == NULL) return;
    if((lv_obj_get_x(obj) != x) || (lv_obj_get_y(obj) != y)) {
        lv_obj_set_pos(obj, x, y);
    }
}

static void ui_set_label_selection(lv_obj_t * obj, int32_t start, int32_t end)
{
    if(obj == NULL) return;
    if(lv_label_get_text_selection_start(obj) != start || lv_label_get_text_selection_end(obj) != end) {
        lv_label_set_text_selection_start(obj, start);
        lv_label_set_text_selection_end(obj, end);
    }
}

static void ui_set_obj_align(lv_obj_t * obj, lv_align_t align)
{
    if(obj == NULL) return;
    // Проверяем текущее выравнивание через стили
    if(lv_obj_get_style_align(obj, LV_PART_MAIN) != align) {
        lv_obj_set_align(obj, align);
    }
}

static void ui_set_img_src(lv_obj_t * obj, const void * src)
{
    if(obj == NULL) return;
    // Сравниваем указатели на источник (картинку)
    if(lv_img_get_src(obj) != src) {
        lv_img_set_src(obj, src);
    }
}

static void ui_set_obj_bg_color(lv_obj_t * obj, lv_color_t color, lv_style_selector_t selector)
{
    if(obj == NULL) return;
    lv_color_t current_color = lv_obj_get_style_bg_color(obj, selector);
    if(lv_color_to_int(current_color) != lv_color_to_int(color)) {
        lv_obj_set_style_bg_color(obj, color, selector);
    }
}

static void ui_set_obj_text_color(lv_obj_t * obj, lv_color_t color, lv_style_selector_t selector)
{
    if(obj == NULL) return;
    lv_color_t current_color = lv_obj_get_style_text_color(obj, selector);
    if(lv_color_to_int(current_color) != lv_color_to_int(color)) {
        lv_obj_set_style_text_color(obj, color, selector);
    }
}

static void ui_set_obj_bg_opa(lv_obj_t * obj, lv_opa_t opa, lv_style_selector_t selector)
{
    if(obj == NULL) return;
    if(lv_obj_get_style_bg_opa(obj, selector) != opa) {
        lv_obj_set_style_bg_opa(obj, opa, selector);
    }
}

static void ui_set_obj_font(lv_obj_t * obj, const lv_font_t * font, lv_style_selector_t selector)
{
    if(obj == NULL || font == NULL) return;
    const lv_font_t * current_font = lv_obj_get_style_text_font(obj, selector);
    if(current_font != font) {
        lv_obj_set_style_text_font(obj, font, selector);
    }
}

static __attribute__((unused)) void ui_set_obj_width(lv_obj_t * obj, int32_t w)
{
    if(obj == NULL) return;
    if(lv_obj_get_width(obj) != w) {
        lv_obj_set_width(obj, w);
    }
}

static void ui_set_bar_value(lv_obj_t * obj, int32_t val, lv_anim_enable_t anim)
{
    if(obj == NULL) return;
    if(lv_bar_get_value(obj) != val) {
        lv_bar_set_value(obj, val, anim);
    }
}

static void ui_set_label_long_mode(lv_obj_t * obj, lv_label_long_mode_t mode)
{
    if(obj == NULL) return;
    if(lv_label_get_long_mode(obj) != mode) {
        lv_label_set_long_mode(obj, mode);
    }
}

static void ui_set_obj_image_recolor(lv_obj_t * obj, lv_color_t color, lv_style_selector_t selector)
{
    if(obj == NULL) return;
    lv_color_t current_color = lv_obj_get_style_image_recolor(obj, selector);
    // Если цвет изменился — записываем новый
    if(lv_color_to_int(current_color) != lv_color_to_int(color)) {
        lv_obj_set_style_image_recolor(obj, color, selector);
    }
}

static void ui_set_obj_image_recolor_opa(lv_obj_t * obj, lv_opa_t opa, lv_style_selector_t selector)
{
    if(obj == NULL) return;
    lv_opa_t current_opa = lv_obj_get_style_image_recolor_opa(obj, selector);
    // Если интенсивность изменилась — записываем новую
    if(current_opa != opa) {
        lv_obj_set_style_image_recolor_opa(obj, opa, selector);
    }
}

//===========================================================================================================================
/* ============================================================================
	  !!! ВРЕМЕННЫЙ ТЕСТ ЭКРАНА «СООБЩЕНИЯ» (ЧАТ). УДАЛИТЬ ПОСЛЕ ПРОВЕРКИ !!!
	  Подменяет реальный снимок сообщений сервера (Alert_MessageSnapshot) на
	  статический тестовый массив, чтобы проверить отрисовку и ПЕРЕЛИСТЫВАНИЕ
	  чата без LoRa (CONFIG_LORA = 0). Сообщений 16, на страницу 6 (CHAT_MAX_LINES)
	  -> три страницы: листаются кнопкой (SHORT), число страниц публикуется в
	  lcd_sys.total_chat_pages.
	  ИМИТАЦИЯ ALERT_MESSAGE («есть непрочитанное сообщение»): chat_test_flag -
	  флаг для отладки: 1 = сообщение пришло. Пока 1, chat_test_alert_poll()
	  (зовётся из LCD_Fill_Template каждый кадр) держит статус ALERT_MESSAGE
	  (Alert_Set); вход в чат имитирует прочтение - снимает флаг и зовёт
	  Alert_MessageMarkRead() (Alert_Clear + MsgAck). Поставить обратно:
	  chat_test_flag = 1 в отладчике.
	  volatile - чтобы значение не выбросил оптимизатор и было видно/меняемо в
	  отладчике.
	  КАК УБРАТЬ: удалить этот блок целиком, вызов chat_test_alert_poll() в
	  LCD_Fill_Template и ветку #if CHAT_TEST_ENABLE в LCD_SubMenuChat.           */
#define CHAT_TEST_ENABLE 1

#if CHAT_TEST_ENABLE
/* 1 = «пришло сообщение»; ставить/снимать в отладчике: chat_test_flag = 1 / 0. */
volatile uint8_t chat_test_flag = 0u;

/* Тестовые тексты (UTF-8), порядок = порядок показа в чате. Короткие, чтобы
	  каждая запись занимала ОДНУ строку (6 записей на страницу, 16 -> 3 страницы). */
static const char * const chat_test_text[] = {
	   "Тест 1: проверка строки чата",
	   "Тест 2: вторая строка",
	   "Тест 3: короткое",
	   "Тест 4: ещё сообщение",
	   "Тест 5: проверка страницы 2",
	   "Тест 6: вторая строка",
	   "Тест 7: короткое",
	   "Тест 8: ещё сообщение",
	   "Тест 9: проверка страницы 3",
	   "Тест 10: вторая строка",
	   "Тест 11: короткое",
	   "Тест 12: ещё сообщение",
	   "Тест 13: проверка страницы 4",
	   "Тест 14: вторая строка",
	   "Тест 15: короткое",
	   "Тест 16: последнее сообщение",
};
#define CHAT_TEST_COUNT ((uint8_t)(sizeof(chat_test_text) / sizeof(chat_test_text[0])))

/* Размер локальных буферов чата: тест даёт больше сообщений, чем реальное
	  кольцо (ALERT_MSG_STORE_COUNT). В рабочем коде - ALERT_MSG_STORE_COUNT. */
#define CHAT_MSG_SLOTS  ((uint8_t)CHAT_TEST_COUNT)

/* Опрос отладочного флага -> статус ALERT_MESSAGE (имитация «пришло/прочитано»).
	  КОНТЕКСТ: поток LVGL Task (LCD_Fill_Template, каждый кадр). */
static void chat_test_alert_poll(void)
{
	if (chat_test_flag != 0u) { Alert_Set(ALERT_MESSAGE); }
	else                      { Alert_Clear(ALERT_MESSAGE); }
}

/* Снимок тестовых сообщений (аналог Alert_MessageSnapshot). Время 0 -> в чате
	  печатается 00:00 (+ рабочий offset). Возврат - число записей.
	  КОНТЕКСТ: поток LVGL Task (LCD_SubMenuChat).                               */
static uint8_t chat_test_snapshot(alert_msg_t *out, uint8_t max)
{
	uint8_t n = 0u;
	for (uint8_t i = 0u; (i < CHAT_TEST_COUNT) && (n < max); i++)
	{
		out[n].time = 0u;
		out[n].seq  = (uint8_t)(i + 1u);
		snprintf(out[n].text, sizeof(out[n].text), "%s", chat_test_text[i]);
		n++;
	}
	return n;
}
#endif

uint8_t state_rotation = 0;
uint8_t state_rotation_old = 0;
uint16_t LCD_Fill_Template(SNS_CFG *pSnsCfg)
{
	/* Здесь был static uint16_t last_tid = 255 - не читался ни разу (смену
	   экрана ниже определяет screen_was_changed), удалён: -Wunused-variable. */
	uint16_t state_screen_change = 0;
	bool screen_was_changed = false;
	uint8_t current_state = IS_STATE_SCREEN();


#if (CONFIG_TYPE_LCD_TFT && VECTOR_SCREEN_ROTATION)
	if (sensors_rotation_changed() != 0u){
		TFT_Rotation(sensors_status.Screen_rotation);   /* из sensors_status */
	}
#endif

	LCD_Image_SET(0);


	LCD_Refresh_Language(APPLANG);

	//-------------------------------
	// 1. Скрытие панелей
	ui_reset_visibility_flags();
	//-------------------------------
	// 2. Инфо-панель

	//-------------------------------
    // 3. Выбор экрана через таблицу (Оптимизация)
    lv_obj_t ** target_scr = &ui_ScreenStart;
    void (*target_init)(void) = ui_ScreenStart_screen_init;

    for (uint8_t i = 0; i < sizeof(scr_map)/sizeof(scr_map[0]); i++) {
        if (scr_map[i].state == current_state) {
            target_scr = (lv_obj_t **)scr_map[i].screen_obj;
            target_init = scr_map[i].init_func;
            break;
        }
    }
    //-------------------------------
    // 4. Логика смены экрана
	if(lv_scr_act() != *target_scr) {
		my_screens = *target_scr;
		_ui_screen_change(target_scr, LV_SCR_LOAD_ANIM_NONE, 0, 0, target_init);
		screen_was_changed = true;
	}


    if(screen_was_changed) {
        lv_timer_handler(); // Даем создать объекты
        /* Экран сменился: прежний уничтожен (scr_unloaded_delete_cb ->
           *_screen_destroy обнуляет указатели SquareLine), новый создан
           init_func'ом из scr_map. Кэши раскладок экрана измерений сбрасываем -
           иначе LCD_Measure() не станет выставлять геометрию заново (см.
           meas_reset_cache). Дёшево: сбрасываем только при смене экрана. */
        meas_reset_cache();
    }

#if CHAT_TEST_ENABLE
 chat_test_alert_poll();   /* ТЕСТ (удалить): опрос флага ALERT_MESSAGE */
#endif
 return state_screen_change;
}

//===========================================================================================================================
void LCD_Image_SET(uint8_t data)
{
	SET_MIRAX(data);
	SET_LORA(data);
	SET_LORA_MESH()(data);
	SET_WIFI(data);
	SET_GPS(data);
	SET_BLE(data);
	SET_EXCHANGE(data);   /* была опечатка SET_EXCHANGE(data;) - лишняя ';' в аргументе */
	SET_LTE_VEC(data);
}

//===========================================================================================================================
void ui_reset_visibility_flags(void)
{
    ui_next_state.info_str   	= true;
    ui_next_state.head_enter 	= true;
    ui_next_state.bar_load 		= true;
}

//===========================================================================================================================
void ui_apply_visibility(void)
{
    // Благодаря нашей "умной" ui_set_obj_hidden,
    // LVGL дернется только если реальное состояние изменилось.
    ui_set_obj_hidden(ui_ImageMirax,     ui_next_state.mirax);
    ui_set_obj_hidden(ui_BarLoad,     	 ui_next_state.bar_load);
    ui_set_obj_hidden(ui_PanelHeadEnter, ui_next_state.head_enter);

    // Иконки
    ui_set_obj_hidden(ui_ImageLora,     ui_next_state.lora);
    ui_set_obj_hidden(ui_ImageGPS,      ui_next_state.gps);
    ui_set_obj_hidden(ui_ImageBLE,		ui_next_state.ble);
    ui_set_obj_hidden(ui_ImageExchange,	ui_next_state.exchange);

    ui_set_obj_hidden(ui_ImageWIFI,    	ui_next_state.wifi);
    ui_set_obj_hidden(ui_ImageLoraMesh, ui_next_state.lora_mesh);

    ui_set_obj_hidden(ui_ImageLTE1,    	ui_next_state.lte_vec);
    ui_set_obj_hidden(ui_ImageLTE2,    	ui_next_state.lte_vec);
    ui_set_obj_hidden(ui_ImageLTE3,    	ui_next_state.lte_vec);
    ui_set_obj_hidden(ui_ImageLTE4,    	ui_next_state.lte_vec);
}

//===========================================================================================================================
// Иконки статусов в заголовке: радиомодуль (ui_ImageLora) + прочие модульные
// иконки (ui_ImageExchange/ui_ImageBLE/ui_ImageGPS) - каждая по своему биту
// ST_COMMON (Avis DisplayIndication). Радиомодуль (ui_ImageLora) - указание
// автора: картинка меняется «в зависимости от конфигурации не только define, а
// и еще ST_COMMON State в SNS_CFG_Type_common».
//   КАРТИНКА - по конфигурации сборки (config_device.h), приоритет по порядку
//   #if (иконка одна, хотя конфигов может быть включено несколько):
//     CONFIG_LORA  -> ui_img_imagehead_lora_png   (assets/ImageHead/Lora.png, 19x13);
//     CONFIG_G4    -> ui_img_imagehead_3g_png     (assets/ImageHead/3G.png, 14x13) -
//                     автор: «CONFIG_G4 (это и 3g тоже)», поэтому иконка 3G;
//     CONFIG_NBIOT -> ui_img_imagehead_nb_iot_png (assets/ImageHead/NB_IoT.png, 32x13).
//   Имена картинок - по актуальному экспорту SquareLine (ui.h): раньше 3G и
//   NB-IoT лежали в ImageMenu, а NB-IoT звалась ui_img_1350761353; после
//   перегенерации проекта обе переехали в ImageHead (переименование автора).
//   ВИДИМОСТЬ - по State (Config_common.State): бит включения модуля, который
//   выставляет Vector_Run_Pre_Init() по тем же CONFIG_* -
//   ST_COMMON_BIT_TURN_ON_LORA для LoRa и ST_COMMON_BIT_TURN_ON_GSM для
//   сотовых (G4/NB-IoT). Модуль выключен (бита нет) - иконка скрыта.
// SET_LORA(c) ИНВЕРСНЫЙ (ui_next_state.lora = !c): c = 1 -> иконка видна;
// применяет флаг ui_apply_visibility() (Menu_Draw зовёт её следом).
// Картинка ставится «умным» ui_set_img_src: пока источник тот же, кадр не
// инвалидируется (иначе lv_image_set_src каждые 100 мс redraw'ил бы заголовок).
// ЗАДЕЛ: в Avis иконка мигала до готовности модуля - SET_LORA(
// state_flashing_system) при get_state_start_flag_lora() == 0; у нас флагов
// готовности модулей пока нет, поэтому мигание не делаем (при появлении -
// параметр state_flashing и else-ветки стандартная практика DisplayIndication).
// КОНТЕКСТ: поток LVGL Task (Menu_Draw, ПОСЛЕ LCD_Fill_Template - его
// LCD_Image_SET(0) гасит все иконки, и ДО ui_apply_visibility).
//===========================================================================================================================
void LCD_RadioIcon(void)
{
	const void *src = NULL;
	uint8_t    on   = 0u;

#if CONFIG_LORA
	src = &ui_img_imagehead_lora_png;
	on  = (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_LORA) != 0u) ? 1u : 0u;
#elif CONFIG_G4
	src = &ui_img_imagehead_3g_png;
	on  = (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_GSM) != 0u) ? 1u : 0u;
#elif CONFIG_NBIOT
	src = &ui_img_imagehead_nb_iot_png;
	on  = (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_NBIOT) != 0u) ? 1u : 0u;
#endif

	if ((src != NULL) && (ui_ImageLora != NULL))
	{
		ui_set_img_src(ui_ImageLora, src);
	}
	SET_LORA(on);

	/* Прочие модульные иконки заголовка - по своим битам ST_COMMON
	   (Avis DisplayIndication: SET_EXCHANGE/SET_BLE/SET_GPS по
	   TEST_STATUS_COMMON_BIT):
	     ui_ImageExchange <- ST_COMMON_BIT_DATA_EXCHANGE (режим обмена, UART5);
	     ui_ImageBLE      <- ST_COMMON_BIT_TURN_ON_BLE;
	     ui_ImageGPS      <- ST_COMMON_BIT_TURN_ON_GPS.
	   Своих битов у иконок WIFI/LoraMesh/LTE-полос в enum ST_COMMON нет -
	   они остаются скрытыми (LCD_Image_SET(0) в LCD_Fill_Template). */
	SET_EXCHANGE((TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_DATA_EXCHANGE) != 0u) ? 1u : 0u);
	SET_BLE((TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_BLE) != 0u) ? 1u : 0u);
	SET_GPS((TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_GPS) != 0u) ? 1u : 0u);
}

//===========================================================================================================================
void LCD_Menu(uint8_t num)
{
    // 1. Формируем список элементов в зависимости от модели
	lv_obj_t * labelsLeft[] = {ui_LabelLeft0, ui_LabelLeft1, ui_LabelLeft2, ui_LabelLeft3};
	lv_obj_t * labelsRight[] = {ui_LabelRight0, ui_LabelRight1, ui_LabelRight2, ui_LabelRight3};
	lv_obj_t * panels[] = {ui_Panel0, ui_Panel1, ui_Panel2, ui_Panel3};

    ui_set_obj_align(labelsLeft[0], LV_ALIGN_LEFT_MID);

    const uint8_t count = 3;

    /* Названия пунктов главного меню: ключи text_labels[] (ROLLER_*) уже есть
       в переводах («Информация», «Настройка», «Контроль подключенного
       оборудования»). Тексты ставим КАЖДЫЙ проход: подменю переиспользуют
       Panel0..3/LabelLeft0..3 под свои строки (INFO растягивает Panel0,
       Connect пишет в LabelLeft1..3), поэтому при возврате в меню названия
       надо восстановить. ui_set_label_text «умный» - без лишней инвалидации. */
    static const uint16_t item_labels[] = {
        (uint16_t)ROLLER_INFO,
        (uint16_t)ROLLER_SETTING,
        (uint16_t)ROLLER_CONNECT_DEVICE,
    };

    for (uint8_t i = 0; i < count; i++) {
    	ui_set_obj_align(labelsLeft[i], LV_ALIGN_LEFT_MID);
        ui_set_label_text(labelsLeft[i], _(text_labels[item_labels[i]]));
        ui_menu_item_set_focus(labelsLeft[i], panels[i], (num == i), false);

        ui_set_obj_hidden(panels[i], false);
        ui_set_obj_hidden(labelsRight[i], true);
        /* INFO растягивает Panel0 под список (строки × INFO_LINE_HEIGHT) -
           возвращаем проектную высоту строки меню (36 px, ui_ScreenMenu.c),
           иначе после INFO первая строка меню остаётся высокой. Геттер
           СТИЛЯ, а не coords: он свежий сразу после set (см. panel_w).   */
        if (lv_obj_get_style_height(panels[i], LV_PART_MAIN) != MENU_LINE_HEIGHT)
        {
            lv_obj_set_height(panels[i], MENU_LINE_HEIGHT);
        }
    }

    /* Panel3/LabelRight3 в главном меню не используются (пунктов 3), но их
       могли показать подменю (Setting/Connect) - гасим, иначе строка висит
       поверх меню. */
    ui_set_obj_hidden(panels[3], true);
    ui_set_obj_hidden(labelsRight[3], true);
}

//===========================================================================================================================
// ------------------------------------------------------------------
// Вариант 1: Одна панель (220px), ui_PanelHeadMenuUp скрыта
// ------------------------------------------------------------------
void LCD_SubMenu_Single(uint8_t num, uint16_t roller)
{
    if (roller >= ROLLER_END) return;

    // Текст на основной панели
    ui_set_obj_align(ui_LabelLeft0, LV_ALIGN_CENTER);
    ui_set_label_text(ui_LabelLeft0, _(text_labels[roller])); // или ваш источник текста
    /* Панель заголовка в дизайне скрыта - показываем (общий вход для
       Info/Setting/Connect: у них Panel0 = строка-заголовок подраздела).  */
    ui_set_obj_hidden(ui_Panel0, false);
    ui_set_obj_hidden(ui_LabelLeft0, false);
    ui_set_obj_hidden(ui_LabelRight0, true);
 //-------------------------------
}
//===========================================================================================================================
// Формат среды для INFO-меню (LCD_SubMenuInfo): ОДИН ЗНАК после точки + единицы.
// Экран измерений (meas_fill) остаётся на ЦЕЛЫХ - требования разные, поэтому
// хелпер INFO отдельный и на meas_fill не влияет.
// Данные уже в физических единицах - активен double-путь драйвера Bosch
// (BME280_DOUBLE_ENABLE в bme280_defs.h), comp_data = °C / %RH / Па.
// На экран INFO: "25.1 °C", "46.3 %", "101.3 кПа"; датчик не ответил - "--".
// КОНТЕКСТ: поток LVGL Task.
//===========================================================================================================================
static int32_t info_round(float v)
{
	return (int32_t)((v >= 0.0f) ? (v + 0.5f) : (v - 0.5f));
}

/* Одна функция на все три величины INFO: значение ×10 -> "целые.десятые"
   плюс единицы. Данные уже в физических единицах (double-путь BME280):
   Temperature - °C, Humidity - %, Pressure - кПа.
   Датчик не ответил (Sensors_ok & SENSORS_OK_BME) - MEAS_NO_DATA.
   num[24] и точности %.7s/%.8s - чтобы snprintf был заведомо по размеру
   (реальные диапазоны драйвера: -40..85 °C, 0..100 %, 30..110 кПа).      */
static void info_fmt_env(char *buf, uint32_t sz, uint8_t kind)
{
	float       v;
	const char *unit;
	char        num[24];
	int32_t     v10;
	uint32_t    u;

	if ((sensors_status.Sensors_ok & SENSORS_OK_BME) == 0u)
	{
		snprintf(buf, sz, "%s", MEAS_NO_DATA);
		return;
	}

	switch (kind)
	{
	case INFO_ENV_HUM:   v = sensors_status.Humidity;    unit = "%";      break;
	case INFO_ENV_PRESS: v = sensors_status.Pressure;    unit = _("кПа"); break;
	default:             v = sensors_status.Temperature; unit = "°C";     break;
	}

	v10 = info_round(v * 10.0f);
	u   = (uint32_t)((v10 < 0) ? -v10 : v10);
	if (u > 9999u) { u = 9999u; }          /* максимум "999.9" */
	snprintf(num, sizeof(num), "%s%u.%u", (v10 < 0) ? "-" : "",
			 (unsigned)(u / 10u), (unsigned)(u % 10u));
	snprintf(buf, sz, "%.7s %.8s", num, unit);
}

void LCD_SubMenuInfo(SNS_CFG *pSnsCfg, uint8_t num)
{
    uint8_t current_page = num;
    LCD_SubMenu_Single(0, ROLLER_INFO);

    struct tm *tm_ptr = gmtime(&tmp_current);

    // Буферы для значений
    /* str_date[16], а не [12]: с приведением полей tm к их фактическим
       диапазонам (uint8_t/uint16_t) худший вывод "%02d.%02d.%04d" =
       3+1+3+1+5+1 = 14 байт. Без приведения GCC считает аргументы
       произвольными int (до 11 цифр) и ругается -Wformat-overflow/-truncation. */
    static char str_date[16], str_time[12];
    static char str_sn_dev[24];
    static char str_hw[12], str_fw[12];
    static char str_sys_err_buf[64];
    static char env_temp_str[24];
    static char env_press_str[24];
    static char env_hum_str[24];

    // Массивы указателей
    const char * labels[60];
    const char * values[60];
    uint8_t total_count = 0;

    // --- 1. Дата и Время (всегда отображаются) ---
    /* snprintf вместо sprintf (размер буфера известен) + аргументы в их реальных
       диапазонах: для gmtime() mday 1..31, mon 1..12, year 1970..2038, поэтому
       вывод всегда "ДД.ММ.ГГГГ" = 10 символов, усечение невозможно. */
    snprintf(str_date, sizeof(str_date), "%02d.%02d.%04d",
             (uint8_t)tm_ptr->tm_mday, (uint8_t)(tm_ptr->tm_mon + 1),
             (uint16_t)(tm_ptr->tm_year + 1900));
    labels[total_count] = _("Дата"); values[total_count++] = str_date;

    snprintf(str_time, sizeof(str_time), "%02d:%02d",
             (uint8_t)tm_ptr->tm_hour, (uint8_t)tm_ptr->tm_min);
    labels[total_count] = _("Время"); values[total_count++] = str_time;

    // --- 2. Заводской номер прибора (всегда отображается) ---
    uint32_t serial = ((uint32_t)pSnsCfg->Config_common.SerialHi << 16) | pSnsCfg->Config_common.SerialLo;
    char sn_buffer[24];
    strcpy(sn_buffer, (char*)SN_Label_Prefix[MIRAX_BACS_BUILD]);

    size_t sn_len = strlen(sn_buffer);

    snprintf(sn_buffer + sn_len, sizeof(sn_buffer) - sn_len, "%08u", (unsigned)serial);


    sprintf(str_sn_dev, "%s", sn_buffer);
    labels[total_count] = _("Зав.номер"); values[total_count++] = str_sn_dev;

    // --- 3. Версии HW/FW (всегда отображаются) ---
    uint16_t hw_ver = pSnsCfg->Config_common.HardwareVersion;
    sprintf(str_hw, "%d.%d", hw_ver / 10, hw_ver % 10);
    labels[total_count] = _("Версия HW"); values[total_count++] = str_hw;

    // Device_About определен глобально в этом файле в зависимости от DEVICE_NUMBER
    labels[total_count] = _("Имя FW");
    values[total_count++] = (char*)Device_Label[MIRAX_BACS_BUILD];

    #ifdef FIRMWARE_VERSION
        uint16_t fw_ver = FIRMWARE_VERSION;
        sprintf(str_fw, "%d.%02d", fw_ver / 100, fw_ver % 100);
    #else
        sprintf(str_fw, "0.00");
    #endif
    labels[total_count] = _("Версия FW"); values[total_count++] = str_fw;

    // --- 4. Цикл по каналам ---


    // --- 5. Системные ошибки ---
    if (pSnsCfg->Config_common.StateErr & ERROR_MASK_ST_2) {
        str_sys_err_buf[0] = '\0';
        bool has_sys_err = false;
        uint32_t state_err_sys = pSnsCfg->Config_common.StateErr;

        for (int i = 0; i < ERROR_COUNT_ST_2; i++) {
            if (TESTBIT(state_err_sys, i)) {
                if (has_sys_err) strcat(str_sys_err_buf, ", ");
                sprintf(str_sys_err_buf + strlen(str_sys_err_buf), "F%X", i);
                has_sys_err = true;
            }
        }
        if (has_sys_err) {
            labels[total_count] = _("Систем. ош.");
            values[total_count++] = str_sys_err_buf;
        }
    }

    // --- 5.1. Температура, влажность и давление ---
    /* INFO: ОДИН знак после точки + единицы - одна функция info_fmt_env().
       Экран измерений (meas_fill) остаётся на целых, это разные требования.
       Данные уже в физических единицах (double-путь драйвера BME280):
       Temperature - °C, Humidity - %, Pressure - кПа.                      */
    info_fmt_env(env_temp_str,  sizeof(env_temp_str),  INFO_ENV_TEMP);
    labels[total_count] = env_labels[APPLANG][0]; values[total_count++] = env_temp_str;

    info_fmt_env(env_hum_str,   sizeof(env_hum_str),   INFO_ENV_HUM);
    labels[total_count] = env_labels[APPLANG][2]; values[total_count++] = env_hum_str;

    info_fmt_env(env_press_str, sizeof(env_press_str), INFO_ENV_PRESS);
    labels[total_count] = env_labels[APPLANG][1]; values[total_count++] = env_press_str;

    // --- 6. Расчет страниц ---
#if (CONFIG_MODEL_LCD == 0)
    const uint8_t LINES_PER_PAGE = 7;
#elif (CONFIG_MODEL_LCD == 1)
    const uint8_t LINES_PER_PAGE = 7;
#endif

    if (total_count == 0) {
    	lcd_sys.total_info_pages = 1;
    } else {
    	lcd_sys.total_info_pages = (total_count + LINES_PER_PAGE - 1) / LINES_PER_PAGE;
    }

    if (current_page >= lcd_sys.total_info_pages) {
        current_page = 0;
    }

    uint8_t start_idx = current_page * LINES_PER_PAGE;
    uint8_t count_on_page = LINES_PER_PAGE;

    if ((start_idx + count_on_page) > total_count) {
        count_on_page = total_count - start_idx;
    }

    // --- 7. Отрисовка ---
    /* выполнен в коде: высота строки INFO_LINE_HEIGHT = 17 px,
       высота Panel1 = число строк страницы × 25; лейблы прижаты к ВЕРХНЕМУ
       краю (имена - слева, значения - справа: оба TOP_LEFT наложились бы
       друг на друга - две колонки). Видимость: в дизайне SquareLine Panel1 и
       LabelRight1 созданы скрытыми - показываем; неиспользуемые на этой
       странице строки меню Panel2/Panel3 гасим (заголовок Panel0 показывает
       LCD_SubMenu_Single, лейблы - LCD_Fill_Info_Page).                    */
    ui_set_obj_hidden(ui_Panel0, false);
    ui_set_obj_hidden(ui_Panel1, true);
    ui_set_obj_hidden(ui_Panel2, true);
    ui_set_obj_hidden(ui_Panel3, true);
    ui_set_obj_align(ui_LabelLeft0, LV_ALIGN_TOP_LEFT);
    ui_set_obj_align(ui_LabelRight0, LV_ALIGN_TOP_RIGHT);
    lv_obj_set_height(ui_Panel0, ((int32_t)count_on_page * INFO_LINE_HEIGHT) + 25);

    /* INFO переиспользует панели меню (Panel0..3): LCD_Menu/LCD_SubMenuSetting
       красят их под выбранный пункт (синий градиент + белый текст) и запоминают
       состояние в LV_STATE_CHECKED/USER_1. Здесь выбора нет - возвращаем всем
       панелям НЕподсвеченный вид (белый фон, чёрный текст), иначе строки INFO
       наследуют подсветку меню. Правые лейблы (значения) set_focus не красит -
       им цвет ставим отдельно. Вызов «умный»: при неизменном состоянии выходит
       сразу, поэтому лишней инвалидации LVGL каждые 100 мс нет.             */
    {
        lv_obj_t *info_panels[] = {ui_Panel0, ui_Panel1, ui_Panel2, ui_Panel3};
        lv_obj_t *info_left[]   = {ui_LabelLeft0, ui_LabelLeft1, ui_LabelLeft2, ui_LabelLeft3};
        lv_obj_t *info_right[]  = {ui_LabelRight0, ui_LabelRight1, ui_LabelRight2, ui_LabelRight3};
        for (uint8_t i = 0u; i < 4u; i++)
        {
            ui_menu_item_set_focus(info_left[i], info_panels[i], false, false);
            ui_set_obj_text_color(info_right[i], lv_color_hex(color_text[1]), LV_PART_MAIN);
        }
    }

    LCD_Fill_Info_Page(ui_LabelLeft0, ui_LabelRight0, labels, values, start_idx, count_on_page);
}

//===========================================================================================================================
// Экран «Сообщения» (чат, SCREEN_TEXT_MESSAGE): ОДИН ui_LabelLeft0, каждая
// запись - «ЧЧ:ММ: текст», каждое сообщение с НОВОЙ строки. Сообщение может
// занимать НЕСКОЛЬКО строк (перенос по ширине панели) - тогда на страницу их
// влезает меньше; сообщения НЕ разрываются между страницами (показываем
// ЦЕЛОКОМ). Число строк записи оцениваем по длине текста (шрифт number14,
// панель 308 px -> ~CHAT_CHARS_PER_LINE символов на строку). num - страница
// (state_submenu); число страниц публикуем в lcd_sys.total_chat_pages. Вход сюда
// уже снял статус ALERT_MESSAGE (Menu_GoTo -> Alert_MessageMarkRead).
// КОНТЕКСТ: поток LVGL Task, вызов из Menu_Draw().
//===========================================================================================================================
/* Число символов (code points) в UTF-8-строке: байты-продолжения (10xxxxxx)
   не считаем - иначе кириллица (2 байта/символ) завышала бы число строк.     */
static uint16_t chat_utf8_len(const char *s)
{
	uint16_t n = 0u;
	if (s == NULL) { return 0u; }
	while (*s != '\0')
	{
		if (((uint8_t)*s & 0xC0u) != 0x80u) { n++; }
		s++;
	}
	return n;
}

/* Оценка числа строк, которые займёт запись «ЧЧ:ММ: текст» (минимум 1). */
static uint8_t chat_msg_lines(const alert_msg_t *m)
{
	uint32_t chars = 7u + (uint32_t)chat_utf8_len(m->text);   /* "ЧЧ:ММ: " + текст */
	uint32_t lines = (chars + CHAT_CHARS_PER_LINE - 1u) / CHAT_CHARS_PER_LINE;
	if (lines == 0u) { lines = 1u; }
	if (lines > 0xFFu) { lines = 0xFFu; }
	return (uint8_t)lines;
}

void LCD_SubMenuChat(SNS_CFG *pSnsCfg, uint8_t num)
{
	static alert_msg_t chat_msg[CHAT_MSG_SLOTS];   /* ТЕСТ: CHAT_MSG_SLOTS (иначе ALERT_MSG_STORE_COUNT) */
	/* Буфер текста страницы: не более CHAT_MAX_LINES записей (каждая >= 1 строки),
	   каждая <= "ЧЧ:ММ: " + ALERT_MSG_UTF8_LEN байт - запас с полем. */
	static char        chat_buf[CHAT_MAX_LINES * (ALERT_MSG_UTF8_LEN + 16u)];
	static char        chat_time[CHAT_MSG_SLOTS][8];
	uint8_t lines_per_msg[CHAT_MSG_SLOTS];
	uint8_t page_start[CHAT_MSG_SLOTS + 1u];
	uint8_t total;
	uint8_t n_pages;
	uint8_t page;
	uint8_t i;
	uint8_t start;
	uint8_t stop;
	uint16_t pos = 0u;

	total = Alert_MessageSnapshot(chat_msg, CHAT_MSG_SLOTS);
#if CHAT_TEST_ENABLE
	/* ТЕСТ (удалить): реальные сообщения LoRa выключены (CONFIG_LORA=0) -
	   подменяем снимок тестовым массивом, чтобы проверить отрисовку чата. */
	total = chat_test_snapshot(chat_msg, CHAT_MSG_SLOTS);
	/* Имитация прочтения: вход в чат снимает флаг «пришло сообщение» (дальше
	   chat_test_alert_poll снимет ALERT_MESSAGE) и помечает LoRa (MsgAck). */
	if (chat_test_flag != 0u) {
		chat_test_flag = 0u;
		Alert_MessageMarkRead();
	}
#endif

	/* Заголовок подраздела (как LCD_SubMenu_Single): Panel0 + LabelLeft0. */
	ui_set_obj_align(ui_LabelLeft0, LV_ALIGN_CENTER);
	ui_set_label_text(ui_LabelLeft0, _("Сообщения"));
	ui_set_obj_hidden(ui_Panel0, false);
	ui_set_obj_hidden(ui_LabelLeft0, false);
	ui_set_obj_hidden(ui_LabelRight0, true);
	ui_set_obj_hidden(ui_Panel1, true);
	ui_set_obj_hidden(ui_Panel2, true);
	ui_set_obj_hidden(ui_Panel3, true);

	if (total == 0u)
	{
		ui_set_obj_align(ui_LabelLeft0, LV_ALIGN_TOP_LEFT);
		lv_obj_set_width(ui_LabelLeft0, (int32_t)CHAT_LABEL_WIDTH);
		lv_label_set_long_mode(ui_LabelLeft0, LV_LABEL_LONG_WRAP);
		ui_set_label_text(ui_LabelLeft0, _("Нет сообщений"));
		lv_obj_set_height(ui_Panel0, CHAT_PANEL_HEIGHT);
		lcd_sys.total_chat_pages = 1u;
		return;
	}

	/* Число строк каждой записи. */
	for (i = 0u; i < total; i++)
	{
		lines_per_msg[i] = chat_msg_lines(&chat_msg[i]);
	}

	/* Разбиение на страницы: копим ЦЕЛЫЕ записи, пока сумма строк <= CHAT_MAX_LINES.
	   Запись, не влезающая вместе с предыдущими, уходит на следующую страницу
	   целиком (page_start[n] - индекс её первой записи).                       */
	n_pages = 0u;
	i = 0u;
	while (i < total)
	{
		uint8_t acc = 0u;
		page_start[n_pages] = i;
		n_pages++;
		while (i < total)
		{
			if (((uint16_t)acc + (uint16_t)lines_per_msg[i] > (uint16_t)CHAT_MAX_LINES) &&
			    (acc > 0u))
			{
				break;
			}
			acc = (uint8_t)(acc + lines_per_msg[i]);
			i++;
		}
	}
	page_start[n_pages] = total;

	page  = (num < n_pages) ? num : 0u;
	start = page_start[page];
	stop  = page_start[page + 1u];
	lcd_sys.total_chat_pages = n_pages;

	/* Сборка текста страницы: "ЧЧ:ММ: текст" + '\n' между записями. */
	for (i = start; i < stop; i++)
	{
		time_t t = (time_t)(chat_msg[i].time + pSnsCfg->Working_data.working_hours_offset);
		struct tm *tm_ptr = gmtime(&t);
		if (tm_ptr != NULL)
		{
			snprintf(chat_time[i], sizeof(chat_time[i]), "%02u:%02u",
			         (unsigned)tm_ptr->tm_hour, (unsigned)tm_ptr->tm_min);
		}
		else
		{
			snprintf(chat_time[i], sizeof(chat_time[i]), "--:--");
		}
		if (i > start)
		{
			if (pos < (uint16_t)(sizeof(chat_buf) - 1u)) { chat_buf[pos++] = '\n'; }
		}
		if (pos < (uint16_t)(sizeof(chat_buf) - 1u))
		{
			int w = snprintf(&chat_buf[pos], sizeof(chat_buf) - pos, "%s: %s",
			                 chat_time[i], chat_msg[i].text);
			if (w > 0) { pos = (uint16_t)(pos + (uint16_t)w); }
		}
	}
	chat_buf[pos] = '\0';

	/* Отрисовка: один label на всю страницу, перенос по ширине панели. */
	ui_set_obj_align(ui_LabelLeft0, LV_ALIGN_TOP_LEFT);
	lv_obj_set_width(ui_LabelLeft0, (int32_t)CHAT_LABEL_WIDTH);
	lv_label_set_long_mode(ui_LabelLeft0, LV_LABEL_LONG_WRAP);
	ui_set_label_text(ui_LabelLeft0, chat_buf);
	lv_obj_set_height(ui_Panel0, CHAT_PANEL_HEIGHT);
}

//===========================================================================================================================
// Экран голосовых сообщений (SCREEN_VOICE_MESSAGE): задел автора - пока только
// заголовок (список/проигрывание появятся вместе с голосовой почтой). Иначе
// после перехода экран остался бы с прежним содержимым.
// КОНТЕКСТ: поток LVGL Task, вызов из Menu_Draw().
//===========================================================================================================================
void LCD_SubMenuVoice(uint8_t num)
{
 (void)num;
 ui_set_obj_align(ui_LabelLeft0, LV_ALIGN_CENTER);
 ui_set_label_text(ui_LabelLeft0, _("Голосовые сообщения"));
 ui_set_obj_hidden(ui_Panel0, false);
 ui_set_obj_hidden(ui_LabelLeft0, false);
 ui_set_obj_hidden(ui_LabelRight0, true);
 ui_set_obj_hidden(ui_Panel1, true);
 ui_set_obj_hidden(ui_Panel2, true);
 ui_set_obj_hidden(ui_Panel3, true);
}

//===========================================================================================================================
void LCD_SubMenuSetting(SNS_CFG *pSnsCfg, uint8_t num)
{
	/* Заголовок подраздела - Panel0. */
	LCD_SubMenu_Single(0, ROLLER_SETTING);

	lv_obj_t *labelsLeft[3]  = {ui_LabelLeft1,  ui_LabelLeft2,  ui_LabelLeft3};
	lv_obj_t *labelsRight[3] = {ui_LabelRight1, ui_LabelRight2, ui_LabelRight3};
	lv_obj_t *panels[3]      = {ui_Panel1,      ui_Panel2,      ui_Panel3};
	const uint8_t rows = (uint8_t)(sizeof(setting_items) / sizeof(setting_items[0]));
	char str_date[16] = "--";
	char str_time[12] = "--";

	/* Текущие значения для правых лейблов: дата и время прибора (как в
	   LCD_Data/LCD_Time; секунды не показываем). */
	{
		time_t now = (time_t)(pSnsCfg->Working_data.working_hours +
		                      pSnsCfg->Working_data.working_hours_offset);
		struct tm *tm_ptr = gmtime(&now);
		if (tm_ptr != NULL)
		{
			snprintf(str_date, sizeof(str_date), "%02u.%02u.%04u",
			         (unsigned)tm_ptr->tm_mday, (unsigned)(tm_ptr->tm_mon + 1),
			         (unsigned)(tm_ptr->tm_year + 1900));
			snprintf(str_time, sizeof(str_time), "%02u:%02u",
			         (unsigned)tm_ptr->tm_hour, (unsigned)tm_ptr->tm_min);
		}
	}

	/* Число пунктов публикуем для навигации (аналог total_info_pages). */
	lcd_sys.total_setting_rows = rows;
	if (num >= rows) { num = 0u; }

	for (uint8_t i = 0u; i < 3u; i++)
	{
		if (i >= rows)
		{
			/* Пунктов меньше трёх - лишние панели и значения гасим. */
			ui_set_obj_hidden(panels[i], true);
			ui_set_obj_hidden(labelsRight[i], true);
			continue;
		}

		const char *value;
		if (setting_items[i] == (uint16_t)ROLLER_DATA) {
			value = str_date;
		}
		else if (setting_items[i] == (uint16_t)ROLLER_LANGUAGE) {
			value = _(lang_names[(pSnsCfg->application_language == EN) ? 1u : 0u]);
		}
		else {
			value = str_time;
		}

		ui_set_obj_align(labelsLeft[i], LV_ALIGN_LEFT_MID);
		ui_set_label_text(labelsLeft[i], _(text_labels[setting_items[i]]));
		ui_menu_item_set_focus(labelsLeft[i], panels[i], (num == i), false);

		/* Текущее значение пункта - справа (цвет как у строки). */
		ui_set_obj_align(labelsRight[i], LV_ALIGN_RIGHT_MID);
		ui_set_label_text(labelsRight[i], value);
		ui_set_obj_text_color(labelsRight[i],
		                      lv_color_hex(color_text[(num == i) ? 0u : 1u]),
		                      LV_PART_MAIN);
		ui_set_obj_hidden(labelsRight[i], false);

		/* Панели строк в дизайне скрыты - показываем (как в LCD_Menu). */
		ui_set_obj_hidden(panels[i], false);
	}
}

//===========================================================================================================================
void LCD_SubMenuConnect(SNS_CFG *pSnsCfg, uint8_t num)
{
	/* Заголовок подраздела - Panel0/LabelLeft0 («Контроль подключенного
	   оборудования»): Panel0 занята заголовком и в списке строк не участвует. */
	LCD_SubMenu_Single(0, ROLLER_CONNECT_DEVICE);

	/* Строк-панелей три (Panel1..3), устройств - четыре (num_connect_device[]).
	   Курсор num (0..3, MENU_CONNECT_ROWS в Menu_vector.c) задаёт отображение:
	     num 0..2 - показываем три строки (элементы 0,1,2 в Panel1..3),
	                подсвечена строка num;
	     num == 3 - показываем ТОЛЬКО четвёртый пункт («Маяки») в Panel1/
	                LabelLeft1, Panel2/Panel3 скрыты.
	   Названия строк переписываются каждый проход (ui_set_label_text «умный»),
	   поэтому при перелистывании LabelLeft1..3 меняют текст. */
	lv_obj_t * labelsLeft[]  = {ui_LabelLeft1, ui_LabelLeft2, ui_LabelLeft3};
	lv_obj_t * labelsRight[] = {ui_LabelRight1, ui_LabelRight2, ui_LabelRight3};
	lv_obj_t * panels[]      = {ui_Panel1, ui_Panel2, ui_Panel3};
	const uint8_t rows  = 3u;
	const uint8_t total = (uint8_t)(sizeof(num_connect_device) / sizeof(num_connect_device[0]));
	const uint8_t last  = (uint8_t)(total - 1u);   /* 3 - «Маяки» */

	if (num >= total) { num = 0u; }

	for (uint8_t i = 0; i < rows; i++) {
		/* idx - элемент списка для этой строки; visible - показывать ли строку. */
		uint8_t idx     = (num == last) ? last : i;
		bool    visible = (num == last) ? (i == 0u) : true;

		ui_set_obj_hidden(labelsRight[i], true);

		if (visible == false) {
			/* Четвёртый пункт показан только в первой строке - остальные гасим. */
			ui_set_obj_hidden(panels[i], true);
			continue;
		}

		ui_set_obj_align(labelsLeft[i], LV_ALIGN_LEFT_MID);
		ui_set_label_text(labelsLeft[i], _(num_connect_device[idx]));
		ui_menu_item_set_focus(labelsLeft[i], panels[i], (num == idx), false);
		ui_set_obj_hidden(panels[i], false);
	}
}

//===========================================================================================================================
/* Число строк в списке устройств каждого типа (порядок = num_connect_device[]):
	  газоанализатор - 1, СИЗ - 7, браслет - 1, маяки - 16. Значение публикуется в
	  lcd_sys.total_device_rows (аналог total_info_pages), откуда предел курсора
	  берёт навигация в menu_navigate. Меняется здесь - только эта таблица. */
static uint8_t LCD_ConnectRows(uint8_t dev)
{
	static const uint8_t rows[4] = { 1u, 7u, 1u, 2u };

	if (dev >= (uint8_t)(sizeof(rows) / sizeof(rows[0]))) { return 0u; }
	return rows[dev];
}

/* MAC-адрес устройства dev (0..3), строка idx (0..LCD_ConnectRows-1).
	  Читаем из конфига (Sns_Cfg_struct.Config_ble.slot).
	  Маяки (CONNECT_DEV_BEACON) MAC не имеют — только namespace.
	  КОНТЕКСТ: поток LVGL Task. */
static void LCD_ConnectMac(uint8_t dev, uint8_t idx, uint8_t *mac)
{
	uint8_t s = 0;

	if (dev == CONNECT_DEV_GAS) {
		s = 0;
	}
	else if (dev == CONNECT_DEV_BRACELET) {
		s = 1;
	}
	else if (dev == CONNECT_DEV_PPE) {
		s = 2;
	}
	else {
		/* Маяки — только namespace, MAC пустой. */
		for (uint8_t i = 0u; i < 6u; i++) { mac[i] = 0u; }
		return;
	}

	s += idx;
	if (s >= SNS_BLE_COUNT) {
		for (uint8_t i = 0u; i < 6u; i++) {
			mac[i] = 0u;
		}
		return;
	}
	memcpy(mac, Sns_Cfg_struct.Config_ble.slot[s].mac_addr, 6);
}

static void LCD_ConnectNamespace(uint8_t dev, uint8_t idx, uint8_t *Name)
{
	if(dev == CONNECT_DEV_BEACON){
		memcpy(Name, Sns_Cfg_struct.Config_ble.beacon[idx].namespace, 10);
	}
}

/* Экран «список устройств выбранного типа» (SCREEN_CONNECT_DEVICE_LIST):
	  Panel0 - имя подменю (Газоанализатор/СИЗ/Браслет/Маяки), строки Panel1..3:
	  LabelLeft - номер устройства (1..N), LabelRight - MAC в hex
	  (AA:BB:CC:DD:EE:FF). Строк в списке - LCD_ConnectRows(dev); показываются
	  окном по 3 с подсветкой курсора num, как в LCD_SubMenuConnect. Число строк
	  публикуется в lcd_sys.total_device_rows (по аналогии с total_info_pages),
	  чтобы menu_navigate знал предел листания списка.
	  КОНТЕКСТ: поток LVGL Task (Menu_Draw), num = menu_status.state_submenu. */
void LCD_SubMenuDeviceList(uint8_t dev, uint8_t num)
{
	lv_obj_t *labelsLeft[3]  = {ui_LabelLeft1,  ui_LabelLeft2,  ui_LabelLeft3};
	lv_obj_t *labelsRight[3] = {ui_LabelRight1, ui_LabelRight2, ui_LabelRight3};
	lv_obj_t *panels[3]      = {ui_Panel1,      ui_Panel2,      ui_Panel3};
	uint8_t total = LCD_ConnectRows(dev);

	if (total == 0u) { dev = 0u; total = LCD_ConnectRows(dev); }   /* неверный тип */
	lcd_sys.total_device_rows = total;
	if (num >= total) { num = 0u; }

	/* Заголовок подменю - имя типа устройства (Panel0 занята заголовком). */
	ui_set_obj_align(ui_LabelLeft0, LV_ALIGN_CENTER);
	ui_set_label_text(ui_LabelLeft0, _(num_connect_device[dev]));
	ui_set_obj_hidden(ui_Panel0, false);

	/* Окно из трёх строк: окно следует за курсором ТОЛЬКО при выходе за его
	   границу. Вниз - курсор становится нижней строкой (start = num-2), вверх -
	   верхней (start = num): так при движении вверх курсор доходит до верха и
	   только потом перелистывает окно. */
	uint8_t start = lcd_sys.device_win_start;
	if (num < start) {
		start = num;
	}
	else if (num >= (uint8_t)(start + 3u)) {
		start = (uint8_t)(num - 2u);
	}
	lcd_sys.device_win_start = start;

	for (uint8_t i = 0u; i < 3u; i++)
	{
		uint8_t idx = (uint8_t)(start + i);
		uint8_t mac[6] = {0};
		uint8_t namespace[10] = {0};
		char    num_str[8];
		char    mac_str[18];

		ui_set_obj_hidden(labelsRight[i], true);

		if (idx >= total)
		{
			/* Строк меньше трёх (ГА/браслет) - лишние панели гасим. */
			ui_set_obj_hidden(panels[i], true);
			continue;
		}

		if(dev == CONNECT_DEV_BEACON){
			LCD_ConnectNamespace(dev, idx, namespace);
			snprintf(num_str, sizeof(num_str), "%u", (unsigned)(idx + 1u));
			snprintf(mac_str, sizeof(mac_str), "%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X",
					 (unsigned)namespace[0], (unsigned)namespace[1], (unsigned)namespace[2],
					 (unsigned)namespace[3], (unsigned)namespace[4], (unsigned)namespace[5],
					 (unsigned)namespace[6], (unsigned)namespace[7], (unsigned)namespace[8],
					 (unsigned)namespace[9]);
		}
		else{
			LCD_ConnectMac(dev, idx, mac);
			snprintf(num_str, sizeof(num_str), "%u", (unsigned)(idx + 1u));
			snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
					 (unsigned)mac[0], (unsigned)mac[1], (unsigned)mac[2],
					 (unsigned)mac[3], (unsigned)mac[4], (unsigned)mac[5]);
		}

		ui_set_obj_align(labelsLeft[i], LV_ALIGN_LEFT_MID);
		ui_set_label_text(labelsLeft[i], num_str);
		ui_menu_item_set_focus(labelsLeft[i], panels[i], (num == idx), false);

		ui_set_obj_align(labelsRight[i], LV_ALIGN_RIGHT_MID);
		ui_set_label_text(labelsRight[i], mac_str);
		/* Цвет значения - как у строки: выбранная - белый, остальные - чёрный. */
		ui_set_obj_text_color(labelsRight[i],
				lv_color_hex(color_text[(num == idx) ? 0u : 1u]), LV_PART_MAIN);
		ui_set_obj_hidden(labelsRight[i], false);

		ui_set_obj_hidden(panels[i], false);
	}
}

//===========================================================================================================================
/* MAC, считанный с интерфейса связи (BLE/LoRa-сканер пока не реализован -
		 нули). Точка расширения: когда появится сканер, читать здесь.
		 КОНТЕКСТ: поток LVGL Task. */
void LCD_MacScan(uint8_t *mac)
{
#if CONFIG_NFS
	nfs_vector_status_t st = nfs_vector_read_mac(VECTOR_NFS_MIN_TIMEOUT_MS);
	if ((st == NFS_OK) && nfs_vector_has_valid_mac()){
		nfs_vector_get_mac(mac);
	}
#else
	for (uint8_t i = 0u; i < 6u; i++) { mac[i] = 0u; }
#endif
}

uint8_t LCD_MacScanGet(uint8_t *mac)
{
#if CONFIG_NFS
	return nfs_vector_get_mac(mac);
#else
	(void)mac;
	return 0u;
#endif
}

/* Сохранить MAC в таблицу используемых адресов.
	  dev — тип устройства, idx — строка в списке, mac[6] — считанный MAC.
	  Маяки (CONNECT_DEV_BEACON) MAC не имеют — только namespace, выходим.
	  КОНТЕКСТ: поток LVGL Task (Menu_vector, подтверждение в окне MAC). */
void LCD_MacStore(uint8_t dev, uint8_t idx, const uint8_t mac[6])
{
#if CONFIG_NFS
	uint8_t s = 0;

	if (dev == CONNECT_DEV_GAS) {
		s = 0;
	}
	else if (dev == CONNECT_DEV_BRACELET) {
		s = 1;
	}
	else if (dev == CONNECT_DEV_PPE) {
		s = 2;
	}
	else {
		/* Маяки — только namespace, MAC не храним. */
		return;
	}

	s += idx;
	if (s >= SNS_BLE_COUNT) return;

	/* Записываем MAC в конфиг (источник истины). */
	memcpy(Sns_Cfg_struct.Config_ble.slot[s].mac_addr, mac, 6);

	/* Помечаем таблицу изменённой и запрашиваем сохранение во flash. */
	if (dev == CONNECT_DEV_GAS) {
		Ble_Table_SetGA(mac);
	}
	else if (dev == CONNECT_DEV_BRACELET) {
		Ble_Table_SetBracelet(mac);
	}
	else if (dev == CONNECT_DEV_PPE) {
		Ble_Table_SetPPE(idx, mac);
	}
//	Ble_Table_Commit();
	cmd_state.save_config = 1u;
#else
	(void)dev;
	(void)idx;
	(void)mac;
#endif
}

/* Всплывающее окно подтверждения MAC (SCREEN_CONNECT_DEVICE_MAC): читает MAC
		 со сканера интерфейса и заполняет панель ввода (ui_LabelHeadEnter/
		 ui_LabelSetEnter/Ok/Back). btn - выбранная кнопка: 0 = «Новый», 1 = «Назад».
		 КОНТЕКСТ: поток LVGL Task (Menu_Draw). */
void LCD_MacInput(uint8_t btn)
{
	uint8_t mac[6] = {0};
	char    mac_str[18];

	if(LCD_MacScanGet(mac)){
		snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
					 (unsigned)mac[0], (unsigned)mac[1], (unsigned)mac[2],
					 (unsigned)mac[3], (unsigned)mac[4], (unsigned)mac[5]);
	}
	else{
		snprintf(mac_str, sizeof(mac_str), "--:--:--:--:--:--");
	}
	ui_update_input_panel_mac(mac_str, btn);
}

//===========================================================================================================================
/* Окно выбора языка (SCREEN_SETTING_LANGUAGE): заголовок «Язык», в
	  ui_LabelSetEnter - название языка. Три позиции: 0 - значение языка,
	  1 - «Сохранить» (Ok), 2 - «Отмена» (Back); выбранная позиция ПОДСВЕЧЕНА
	  (ui_menu_item_set_focus), без мигания. КОНТЕКСТ: поток LVGL Task. */
void LCD_Language(uint8_t lang, uint8_t rank)
{
	const char *name = _(lang_names[(lang == (uint8_t)EN) ? 1u : 0u]);

	/* Заголовок «Язык», тексты кнопок (btn_table по ROLLER_LANGUAGE) и
	   подсветка выбранной позиции: значение языка / «Сохранить» / «Отмена». */
	ui_update_input_panel_head_enter(name, (int8_t)rank, -1, 1u, 2u,
	                                 (uint16_t)ROLLER_LANGUAGE);
}

//===========================================================================================================================
/* Окно ввода пароля (SCREEN_SETTING_PASSWORD): заголовок «Введите пароль»,
    в ui_LabelSetEnter — набранное число (3 разряда, мигает текущий разряд).
    Позиции: 0..2 — разряды числа, 3 — «Подтвердить» (Ok), 4 — «Отмена» (Back).
    КОНТЕКСТ: поток LVGL Task. */
void LCD_Password(uint16_t value, uint8_t rank, uint8_t state_flashing)
{
	char pwd_str[18];
    sprintf(pwd_str, "%03d", value);
    //-------------------------------
	int8_t b_idx = (state_flashing && (rank >= 0) && (rank <= 2)) ? (rank) : -1;

	/* Заголовок «Введите пароль», тексты кнопок и подсветка выбранной
	   позиции. Ok/Back — позиции 3/4. */
	ui_update_input_panel_head_enter(pwd_str, rank, b_idx, 3, 4, ROLLER_PASSWORD);
}

//===========================================================================================================================
// ЭКРАН ИЗМЕРЕНИЙ (SCREEN_MEASURE -> ui_ScreenMeasurements): ФУНКЦИИ
// Все макросы, структуры и таблицы этого экрана (meas_layout[], meas_panel[],
// meas_pages[], кэши раскладок, MEAS_*) - В ОДНОМ МЕСТЕ, в блоке данных в
// начале файла (замечание автора: «структуры и макросы и константы определи в
// файле где-то в одном месте, по середине файла между функциями не надо»).
// Здесь только код: meas_reset_cache(), форматирование (meas_f2i/meas_fmt_*),
// подбор шрифта (meas_set_value), режим одной панели LCD_Measure(), наполнение
// данными meas_fill() и экран целиком LCD_MeasureScreen().
//===========================================================================================================================
static void meas_reset_cache(void)
{
	for (uint8_t i = 0u; i < 2u; i++) {
		m_cache.mode[i]     = (uint8_t)MEAS_MODE_END;
		m_cache.pnl[i]      = NULL;
		m_cache.value[i][0] = '\0';
	}
}

//===========================================================================================================================
// Форматирование значений
//===========================================================================================================================
/* Округление float к целому без lroundf() (не тянем libm). */
static int32_t meas_f2i(float v)
{
	return (int32_t)((v >= 0.0f) ? (v + 0.5f) : (v - 0.5f));
}

/* Число с одним знаком после точки из значения x10: 235 -> "23.5", -53 ->
   "-5.3", 1013 -> "101.3". Знак печатаем сами, чтобы -0.5 не стало "0.-5". */
static void meas_fmt_x10(char *buf, uint32_t sz, int32_t v10)
{
	int32_t a = (v10 < 0) ? -v10 : v10;
	snprintf(buf, sz, "%s%d.%u", (v10 < 0) ? "-" : "", (int)(a / 10), (unsigned)(a % 10));
}

/* Целое число: 7 -> "7". */
static void meas_fmt_int(char *buf, uint32_t sz, int32_t v)
{
	snprintf(buf, sz, "%d", (int)v);
}

/* Координата из gps_nav.lat_scaled/lon_scaled (градусы x1e-7) в виде
   "55.678490 N" (формат автора: 6 знаков после точки + полушарие). */
static void meas_fmt_coord(char *buf, uint32_t sz, int32_t scaled, char pos_hemi, char neg_hemi)
{
	int32_t a    = (scaled < 0) ? -scaled : scaled;
	int32_t deg  = a / 10000000;              /* целые градусы                  */
	int32_t frac = (a % 10000000) / 10;       /* 6 знаков после точки           */
	snprintf(buf, sz, "%d.%06ld %c", (int)deg, (long)frac,
			 (scaled < 0) ? neg_hemi : pos_hemi);
}

//===========================================================================================================================
// Режим ОДНОЙ панели: раскладка из meas_layout[mode] + текст.
// panel: 0 = PanelMeasure (левая, x=-79), 1 = PanelMeasure1 (правая, x=+80)
// mode : MEAS_* (TFT_indicator.h); MEAS_NONE - погасить панель
// value/name/units: готовые строки; NULL = текст элемента не менять
// КОНТЕКСТ: поток LVGL Task (Menu_Draw -> LCD_MeasureScreen).
//===========================================================================================================================
void LCD_Measure(uint8_t panel, uint8_t mode, const char *value, const char *name, const char *units)
{
	const meas_layout_t *L;
	lv_obj_t *pnl, *img, *val, *nm, *un;
	int32_t   panel_w;       /* ширина панели из раскладки (152 или 311)      */

	if ((panel > 1u) || (mode >= (uint8_t)MEAS_MODE_END)) { return; }
	L = &meas_layout[mode];

	/* Ширину берём ИЗ РАСКЛАДКИ, а не lv_obj_get_width(pnl): obj->coords
	   пересчитываются только на следующем проходе layout (lv_obj_update_layout
	   зовётся из lv_timer_handler), т.е. сразу после lv_obj_set_size() геттер
	   вернул бы СТАРЫЙ размер. */
	panel_w = (L->full_width != 0u) ? MEAS_PANEL_W_FULL : MEAS_PANEL_W_HALF;

	pnl = *(meas_panel[panel].panel);
	img = *(meas_panel[panel].img);
	val = *(meas_panel[panel].val);
	nm  = *(meas_panel[panel].name);
	un  = *(meas_panel[panel].units);

	/* Экран измерений ещё не создан (ui_ScreenMeasurements_screen_init() зовёт
	   LCD_Fill_Template при первом переходе на SCREEN_MEASURE) - рисовать нечем. */
	if (pnl == NULL) { return; }

	/* Панель в этой странице не участвует (вторая заняла весь контейнер). */
	if (mode == (uint8_t)MEAS_NONE)
	{
		ui_set_obj_hidden(pnl, true);
		return;
	}

	/* Геометрия и стили зависят ТОЛЬКО от режима, поэтому ставим их при смене
	   режима ИЛИ когда экран пересоздан (SquareLine уничтожает экран при уходе:
	   scr_unloaded_delete_cb -> ui_ScreenMeasurements_screen_destroy обнуляет
	   указатели, при возврате screen_init создаёт объекты заново; главный
	   признак пересоздания - meas_reset_cache() из LCD_Fill_Template, сравнение
	   указателя панели ниже - лишь подстраховка, адреса в куче LVGL повторяются).
	   Каждый проход это делать НЕЛЬЗЯ: lv_obj_get_x() возвращает вычисленную
	   координату, а не x из стиля, поэтому «умный» ui_set_obj_pos не отличит
	   «уже стоит» от «надо поставить» и будет звать lv_obj_set_pos() ->
	   lv_obj_refresh_style() -> инвалидацию экрана каждые 100 мс. */
	if ((m_cache.mode[panel] != mode) || (m_cache.pnl[panel] != pnl)) {
		m_cache.mode[panel]     = mode;
		m_cache.pnl[panel]      = pnl;
		m_cache.value[panel][0] = '\0';
	}

	ui_set_obj_hidden(pnl, false);

	{
		/* Панель: половина контейнера или весь экран. */
		ui_set_obj_pos(pnl, (L->full_width != 0u) ? MEAS_PANEL_X_FULL
							: ((panel == 0u) ? MEAS_PANEL_X_LEFT : MEAS_PANEL_X_RIGHT), 0);
		ui_set_obj_size(pnl, panel_w, MEAS_PANEL_H);

		/* Иконка режима. */
		if (img != NULL)
		{
			if (L->img_src != NULL) { ui_set_img_src(img, L->img_src); }
			ui_set_obj_align(img, L->img_align);
			ui_set_obj_pos(img, L->img_x, L->img_y);
		}
	}
	ui_set_obj_hidden(img, (L->img_visible == 0u));

	/* Значение (LabelMeas). */
	if (val != NULL)
	{
		ui_set_obj_align(val, L->val_align);
		ui_set_obj_pos(val, L->val_x, L->val_y);
		/* Цвет берём из палитры темы (textcolor - чёрный 0x000000, textcolor2 -
		   зелёный 0x43CD91), а не константой: смена темы (ui_theme_idx)
		   продолжит работать. Массив темы сам распадается в указатель, поэтому
		   «&_ui_theme_color_*» здесь было бы указателем НА МАССИВ. */
		const ui_theme_variable_t *theme_color = (L->val_color2 != 0u)
				? _ui_theme_color_textcolor2 : _ui_theme_color_textcolor;
		ui_set_obj_text_color(val,
				lv_color_hex((uint32_t)ui_get_theme_value(theme_color)),
				LV_PART_MAIN);
	}
	ui_set_obj_hidden(val, (L->val_visible == 0u));
	if (L->val_visible != 0u && value != NULL) {
		ui_set_label_text(val, value);
	}

	/* Подпись (LabelMeasName): имя величины, единицы (RSSI) или строка ошибки. */
	if (nm != NULL)
	{
		ui_set_obj_align(nm, L->name_align);
		ui_set_obj_pos(nm, L->name_x, L->name_y);
		ui_set_obj_font(nm, L->name_font, LV_PART_MAIN);
		/* «Ошибки»: строка во всю ширину панели (минус паддинги темы) - текст у
		   левого края (name_fixed_width=1 при переносе строк); иначе ширина по
		   содержимому - как в дизайне SquareLine. Ставим только при смене
		   раскладки: LV_SIZE_CONTENT с фактической шириной не сравнивается, и
		   ui_set_obj_width дёргал бы lv_obj_set_width() зря. Паддинги читаем из
		   СТИЛЕЙ (они свежи всегда), а не через lv_obj_get_content_width(). */
		if ((L->name_line != 0u) || (L->name_fixed_width != 0u))
		{
			lv_obj_set_width(nm, panel_w - lv_obj_get_style_pad_left(pnl, LV_PART_MAIN)
										  - lv_obj_get_style_pad_right(pnl, LV_PART_MAIN));
		}
		else
		{
			lv_obj_set_width(nm, LV_SIZE_CONTENT);
		}
	}
	ui_set_obj_hidden(nm, (L->name_visible == 0u));
	if (nm != NULL)
	{
		ui_set_label_long_mode(nm, (L->name_line != 0u) ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_WRAP);
		if (name != NULL) { ui_set_label_text(nm, name); }
	}

	/* Единицы (LabelMeasUnits). */
	if (un != NULL)
	{
		ui_set_obj_align(un, L->units_align);
		ui_set_obj_pos(un, L->units_x, L->units_y);
		ui_set_obj_font(un, L->units_font, LV_PART_MAIN);
	}
	ui_set_obj_hidden(un, (L->units_visible == 0u));
	if ((L->units_visible != 0u) && (un != NULL) && (units != NULL))
	{
		ui_set_label_text(un, units);
	}
}

//===========================================================================================================================
// Наполнение строк режима данными прибора.
// Что в проекте УЖЕ есть:
//   температура/влажность/давление - sensors_status (BME280, CONFIG_BME):
//       Temperature = °C×100, Humidity = %×1024, Pressure = гПа×10 (= кПа×100),
//       Sensors_ok & SENSORS_OK_BME = датчик ответил при инициализации;
//   координаты/спутники/сигнал     - gps_nav (CONFIG_GPS): lat/lon_scaled =
//       градусы×1e-7, satellites_used, navigation (1 = фикс есть),
//       signal_db_hz = C/No «золотой четвёрки» (решение автора: уровень
//       сигнала на экране измерений берём отсюда; на экране он подписан
//       «RSSI:» без единиц, дБм появятся с BLE/LoRa-источником);
//   ошибки                         - current_text[128] (заполняет
//       LCD_UpdateErrorDisplay() этого файла, вызов - в Menu_Draw);
//       режим MEAS_ERR в ротацию страниц не входит - вызывается напрямую.
// Источников ПОКА НЕТ (решение автора - заглушки) -> MEAS_NO_DATA:
//   AQI    - датчика качества воздуха нет (в LoRa-журнале поле aqi - задел);
//   пульс  - API Lora_SetPulseData() есть, данных с пульсометра нет;
//   голосовые/чат - CONFIG_LORA = 0 (текстовые сообщения: Lora_GetMessage()).
// Если понадобится RSSI в дБм (а не C/No от GPS) - кандидаты:
//   Ble_telemetry.beacons[].Rssi / ppe[].Rssi (модуль MK01, CONFIG_BLE),
//   RSSI LoRa-модуля (CONFIG_LORA); правка - только в case MEAS_RSSI ниже.
// Когда источник появится - правится ТОЛЬКО этот switch.
//===========================================================================================================================
//===========================================================================================================================
// Текущий статус LoRa для MEAS_ST_LORA: какой именно бит ControlLora активен.
// Приоритет (стандартный паттерн Indication): Эвакуация > SOS > SOS группы > Группа назад > Зона > Группа.
// NULL = активного статуса нет. КОНТЕКСТ: поток LVGL Task.
//===========================================================================================================================
static const char *LCD_LoraStatusText(void)
{
#if CONFIG_LORA
  uint16_t c = Lora_GetControlLora();
  if (TESTBIT(c, ST_LORA_BIT_EVACUATION)) { return _("Эвакуация"); }
  if (TESTBIT(c, ST_LORA_BIT_SOS))        { return _("SOS"); }
  if (TESTBIT(c, ST_LORA_BIT_SOS_GROUP))  { return _("SOS группа"); }
  if (TESTBIT(c, ST_LORA_BIT_BACK_GROUP)) { return _("Группа назад"); }
  if (TESTBIT(c, ST_LORA_BIT_ZONE))       { return _("Зона"); }
  if (TESTBIT(c, ST_LORA_BIT_GROUP))      { return _("Группа"); }
#endif
  return NULL;
}

static void meas_fill(uint8_t mode, char *value, char *name, char *units)
{
	value[0] = '\0';
	name[0]  = '\0';
	units[0] = '\0';

	switch (mode)
	{
	case MEAS_TEMP:
		/* °C×100 -> ×10: один знак после точки (решение автора) */
		if ((sensors_status.Sensors_ok & SENSORS_OK_BME) != 0u)
		{
			meas_fmt_int(value, MEAS_VALUE_SZ, meas_f2i(sensors_status.Temperature));
		}
		else { snprintf(value, MEAS_VALUE_SZ, "%s", MEAS_NO_DATA); }
		snprintf(name,  MEAS_NAME_SZ,  "%s", "T");
		snprintf(units, MEAS_UNITS_SZ, "%s", "°C");
		break;

	case MEAS_HUM:
		/* %×1024 -> целые % */
		if ((sensors_status.Sensors_ok & SENSORS_OK_BME) != 0u)
		{
			meas_fmt_int(value, MEAS_VALUE_SZ, meas_f2i(sensors_status.Humidity));
		}
		else { snprintf(value, MEAS_VALUE_SZ, "%s", MEAS_NO_DATA); }
		snprintf(name,  MEAS_NAME_SZ,  "%s", "H");
		snprintf(units, MEAS_UNITS_SZ, "%s", "%");
		break;

	case MEAS_PRESS:
		/* гПа×10 = кПа×100 -> ×10: "101.3" (единицы кПа, решение автора) */
		if ((sensors_status.Sensors_ok & SENSORS_OK_BME) != 0u)
		{
			meas_fmt_int(value, MEAS_VALUE_SZ, meas_f2i(sensors_status.Pressure));
		}
		else { snprintf(value, MEAS_VALUE_SZ, "%s", MEAS_NO_DATA); }
		/* Подписи T/H/P, «°C», «%», «AQI», «RSSI:» - международные, в таблицы
		   переводов не заносим; «кПа» и «уд./мин» - русские, поэтому помечены
		   _() (lv_i18n) и добавлены в lv_i18n.c: en-GB «kPa» / «bpm». */
		snprintf(name,  MEAS_NAME_SZ,  "%s", "P");
		snprintf(units, MEAS_UNITS_SZ, "%s", _("кПа"));
		break;

	case MEAS_COORD:
		/* LabelMeas скрыт: широта - в подписи, долгота - в «единицах» (обе
		   строки шрифтом number36). Нет фикса - заглушка в обеих строках. */
#if CONFIG_GPS
		if (gps_nav.navigation == 1)
		{
			meas_fmt_coord(name,  MEAS_NAME_SZ,  gps_nav.lat_scaled, 'N', 'S');
			meas_fmt_coord(units, MEAS_UNITS_SZ, gps_nav.lon_scaled, 'E', 'W');
		}
		else
#endif /* CONFIG_GPS */
		{
			snprintf(name,  MEAS_NAME_SZ,  "%s", MEAS_NO_DATA);
			snprintf(units, MEAS_UNITS_SZ, "%s", MEAS_NO_DATA);
		}
		break;

	case MEAS_AQI:
		snprintf(value, MEAS_VALUE_SZ, "%s", MEAS_NO_DATA);   /* датчика AQI нет */
		snprintf(name,  MEAS_NAME_SZ,  "%s", "AQI");
		break;

	case MEAS_HEART:
		/* Подпись - «уд./мин» (макет), стоит под иконкой справа сверху;
		   помечена _() - в lv_i18n.c добавлен перевод en-GB «bpm».      */
		snprintf(value, MEAS_VALUE_SZ, "%s", MEAS_NO_DATA);   /* пульсометра нет */
		snprintf(name,  MEAS_NAME_SZ,  "%s", _("уд./мин"));
		break;

	case MEAS_RSSI:
		/* Уровень сигнала - C/No от GPS (решение автора): gps_nav.signal_db_hz,
		   среднее четырёх лучших спутников из GSV, один знак после точки;
		   0 = данных нет (нет фикса/модуль молчит) -> заглушка. Обозначение на
		   экране - «RSSI:» по макету, БЕЗ единиц (число и есть уровень). Если
		   захочется отдельно подписать именно качество GPS-сигнала, стандартное
		   обозначение - «C/No» (отношение несущая/шум, те самые дБ-Гц): правка
		   одной строки ниже. «42.5» в number85 = 167 px > 152, поэтому значение
		   уедет в number36 (автоподбор); «RSSI:» = 52 px при x=-40 -> 10..62,
		   влезает. */
		snprintf(name, MEAS_NAME_SZ, "%s", "RSSI:");
#if CONFIG_GPS
		if (gps_nav.signal_db_hz > 0.0f)
		{
			meas_fmt_x10(value, MEAS_VALUE_SZ, meas_f2i(gps_nav.signal_db_hz * 10.0f));
			break;
		}
#endif /* CONFIG_GPS */
		snprintf(value, MEAS_VALUE_SZ, "%s", MEAS_NO_DATA);
		break;

	case MEAS_SAT:
		/* Подпись скрыта раскладкой (в макете только иконка и число) */
#if CONFIG_GPS
		meas_fmt_int(value, MEAS_VALUE_SZ, (int32_t)gps_nav.satellites_used);
#else
		snprintf(value, MEAS_VALUE_SZ, "%s", MEAS_NO_DATA);
#endif /* CONFIG_GPS */
		break;

	case MEAS_ERR:
		/* Текст текущей ошибки: LCD_UpdateErrorDisplay() ротует очередь ошибок
		   (error_queue) раз в секунду по фазе мигания. Ошибок нет - пишем. */
		if ((lcd_err.count != 0u) && (lcd_err.current_text[0] != '\0'))
		{
			snprintf(name, MEAS_NAME_SZ, "%s", lcd_err.current_text);
		}
		else
		{
			/* _() - перевод en-GB «No errors» (lv_i18n.c) */
			snprintf(name, MEAS_NAME_SZ, "%s", _("Ошибок нет"));
		}
		break;

	case MEAS_VOICE:
	case MEAS_CHAT:
		/* Только иконка (все подписи скрыты раскладкой) - счётчик сообщений
		   появится вместе с CONFIG_LORA. */
		break;

	case MEAS_ST_LORA:
	{
		const char *st = LCD_LoraStatusText();
		snprintf(value, MEAS_VALUE_SZ, "%s", (st != NULL) ? st : MEAS_NO_DATA);
		break;
	}

	default:   /* MEAS_DEFAULT / MEAS_NONE: тексты не трогаем */
		break;
	}
}

//===========================================================================================================================
// Экран измерений ЦЕЛИКОМ: страница state_menu -> режимы обеих панелей + данные.
// num = menu_status.state_menu (0..VECTOR_MEASURE_PAGES-1); выход за предел -
// первая страница (как current_page в LCD_SubMenuInfo).
// КОНТЕКСТ: поток LVGL Task, вызов из Menu_Draw() каждые 100 мс.
//===========================================================================================================================
void LCD_MeasureScreen(uint8_t num)
{
	static char value[2][MEAS_VALUE_SZ];
	static char name[2][MEAS_NAME_SZ];
	static char units[2][MEAS_UNITS_SZ];
	/* Фаза чередования «страница / ошибка» (указание автора: показывать MEAS_ERR
	   вместе с текущей страницей, например по 3 с). 0 = страница, 1 = ошибка;
	   сбрасывается в 0, как только очередь ошибок пуста. */
//	static uint8_t meas_err_phase = 0u;
	uint8_t page = (num >= (uint8_t)VECTOR_MEASURE_PAGES) ? 0u : num;
	uint8_t i;

	/* ЧЕРЕДОВАНИЕ С ОШИБКОЙ: error_queue_count/error_display_index ведёт
	   LCD_UpdateErrorDisplay() (Menu_Draw зовёт её ДО отрисовки экрана, текст -
	   current_error_text, его и печатает meas_fill(MEAS_ERR)). Пока ошибки есть,
	   раз в TIME_RTC_DISP_FLASHING_ERR (3 с) меняем фазу: половину времени
	   показывается обычная страница, половину - строка ошибки на весь контейнер.
	   Таймер - TIMER_RTC_DISP_FLASHING_ERR («Таймер переключения ошибок на
	   экране»), взводится здесь же; сам текст ошибки ротует
	   LCD_UpdateErrorDisplay раз в секунду, поэтому за 3 с ошибки из очереди
	   успевают смениться. Номера страниц чередование НЕ трогает: ошибки
	   исчезли - показ продолжается с той же страницы.                      */
//	if (lcd_err.count == 0u)
//	{
//		meas_err_phase = 0u;
//		RESET_TIMER_RTC(TIMER_RTC_DISP_FLASHING_ERR);
//	}
//	else if (TEST_TIMER_RTC(TIMER_RTC_DISP_FLASHING_ERR) != 0)
//	{
//		meas_err_phase = (uint8_t)!meas_err_phase;
//		START_TIMER_RTC(TIMER_RTC_DISP_FLASHING_ERR, TIME_RTC_DISP_FLASHING_ERR);
//	}
//	else if (TEST_TIMER_RUN_RTC(TIMER_RTC_DISP_FLASHING_ERR) == 0u)
//	{
//		START_TIMER_RTC(TIMER_RTC_DISP_FLASHING_ERR, TIME_RTC_DISP_FLASHING_ERR);
//	}

//	if (meas_err_phase != 0u)
//	{
//		/* Ошибка вместо страницы: MEAS_ERR - full_width (x=0, w=311), правая
//		   панель гасится (MEAS_NONE). Подсветку выбора «Сообщения» гасим - на
//		   строке ошибки выбирать нечего (обе функции детектят изменение и
//		   лишний раз кадр не инвалидируют).                                */
//		meas_fill((uint8_t)MEAS_ERR, value[0], name[0], units[0]);
//		LCD_Measure(0u, (uint8_t)MEAS_ERR, value[0], name[0], units[0]);
//		LCD_Measure(1u, (uint8_t)MEAS_NONE, NULL, NULL, NULL);
//		ui_menu_item_set_focus(NULL, ui_PanelMeasure,  false, false);
//		ui_menu_item_set_focus(NULL, ui_PanelMeasure1, false, false);
//		ui_menu_item_set_recolor(ui_ImageMeas,  false);
//		ui_menu_item_set_recolor(ui_ImageMeas1, false);
//		return;
//	}

	/* ЧЕРЕДОВАНИЕ «страница / статус LoRa» (только главный экран): пока есть
	   активный статус LoRa, раз в TIME_RTC_DISP_FLASHING_ERR (3 с) меняем фазу:
	   половина времени - обычная страница, половина - MEAS_ST_LORA на весь
	   контейнер. Номер страницы не меняется; статус исчез - показ страницы. */
	{
		static uint8_t meas_lora_phase = 0u;
		const char *lora_st = LCD_LoraStatusText();
		if (lora_st == NULL)
		{
			meas_lora_phase = 0u;
			RESET_TIMER_RTC(TIMER_RTC_DISP_FLASHING_ERR);
		}
		else if (TEST_TIMER_RTC(TIMER_RTC_DISP_FLASHING_ERR) != 0)
		{
			meas_lora_phase = (uint8_t)!meas_lora_phase;
			START_TIMER_RTC(TIMER_RTC_DISP_FLASHING_ERR, TIME_RTC_DISP_FLASHING_ERR);
		}
		else if (TEST_TIMER_RUN_RTC(TIMER_RTC_DISP_FLASHING_ERR) == 0u)
		{
			START_TIMER_RTC(TIMER_RTC_DISP_FLASHING_ERR, TIME_RTC_DISP_FLASHING_ERR);
		}
		if (meas_lora_phase != 0u)
		{
			meas_fill((uint8_t)MEAS_ST_LORA, value[0], name[0], units[0]);
			LCD_Measure(0u, (uint8_t)MEAS_ST_LORA, value[0], name[0], units[0]);
			LCD_Measure(1u, (uint8_t)MEAS_NONE, NULL, NULL, NULL);
			ui_menu_item_set_focus(NULL, ui_PanelMeasure,  false, false);
			ui_menu_item_set_focus(NULL, ui_PanelMeasure1, false, false);
			ui_menu_item_set_recolor(ui_ImageMeas,  false);
			ui_menu_item_set_recolor(ui_ImageMeas1, false);
			return;
		}
	}

	for (i = 0u; i < 2u; i++)
	{
		uint8_t mode = meas_pages[page][i];
		meas_fill(mode, value[i], name[i], units[i]);
		LCD_Measure(i, mode, value[i], name[i], units[i]);
	}

	/* Страницы 5 и 6 - ОДНА страница «Сообщения» (панель голосовых | панель
	   чата): подсвеченная панель и есть выбранный пункт, LONG Button3 уведёт
	   на её экран (5 -> SCREEN_VOICE_MESSAGE, 6 -> SCREEN_TEXT_MESSAGE, ветки
	   в menu_navigate). Подсветка - те же средства, что у пунктов меню: фон
	   панели красит ui_menu_item_set_focus() (синий градиент / белый), иконку
	   в белый - ui_menu_item_set_recolor(). Зовём каждый проход: обе функции
	   сами сравнивают состояние и ничего не трогают, пока выбор не сменился;
	   при уходе со страницы выбор гаснет (обе панели белые, иконки цветные). */
	ui_menu_item_set_focus(NULL, ui_PanelMeasure,  (page == 5u), false);
	ui_menu_item_set_focus(NULL, ui_PanelMeasure1, (page == 6u), false);
	ui_menu_item_set_recolor(ui_ImageMeas,  (page == 5u));
	ui_menu_item_set_recolor(ui_ImageMeas1, (page == 6u));
}

//===========================================================================================================================
/* Индикация батареи верхней панели (top layer: ui_BarBattery + ui_LabelPercent,
   Avis DisplayChargeIndication).
   precent        - заряд % из sensors_status.battery_charge_percent (MAX17048);
   state_flashing - фаза, инвертируемая раз в секунду (Menu_Draw,
                    TIMER_RTC_DISP_FLASHING_CHARGE): на каждой инверсии
                    «зарядка» добавляет сегмент +10% и гонит его до 100.
   Зарядка = ST_COMMON_BIT_BAT_CHARGE (ставит машина батареи Battery_System);
   после выдергивания провода анимация держится ещё LCD_BATTERY_CHARGE_HOLD_MS.
   ВРЕМЯ: тик RTOS проекта VTICK_MS() (vector_tick.h, ThreadX 10 мс) - портовские
   TickType_t/xTaskGetTickCount()/pdMS_TO_TICKS() из Avis здесь не существуют. */
void LCD_Battery(uint16_t precent, uint16_t state_flashing)
{
	uint16_t precent_disp = precent;
    static uint32_t charge_end_ms = 0;   // до какой метки (мс) держать «зарядку»
    uint8_t is_charging_active = 0;
    uint32_t current_ms = VTICK_MS();

    if (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_BAT_CHARGE)) {
        // Провод подключен: рассчитываем точку окончания (сейчас + задержка удержания)
        charge_end_ms = current_ms + LCD_BATTERY_CHARGE_HOLD_MS;
        is_charging_active = 1;
    }
    else {
        // Провода нет: проверяем, не ушло ли текущее время за точку окончания.
        // Знаковая разница беззнаковых меток корректна и при переполнении счётчика мс:
        if ((int32_t)(charge_end_ms - current_ms) > 0) {
            is_charging_active = 1; // Время удержания еще НЕ истекло
        }
    }

	if(is_charging_active){
#if (CONFIG_BATTERY == 1)
		precent_disp = 0;
#endif
		if(((lcd_bat.charge_flag == 0) && (state_flashing)) ||
				((lcd_bat.charge_flag) && (state_flashing == 0))){
			if((precent_disp + lcd_bat.charge_count) >= 100){
				lcd_bat.charge_count = 0;
			}
			lcd_bat.charge_flag = state_flashing;
			lcd_bat.charge_count += 10;
			if((precent_disp + lcd_bat.charge_count) > 100){
				lcd_bat.charge_count = 100;
			}
		}
		precent_disp = precent_disp + lcd_bat.charge_count;
	}
	else{
		lcd_bat.charge_count = 0;
		if(precent_disp <= BAT_LIM_PERCENT(BAT_LIM_1)){
			precent_disp = 0;
		}
	}

	ui_set_bar_value(ui_BarBattery, precent_disp, LV_ANIM_OFF);
	/* Текст % (str_lcd - uint8_t[], поэтому (char*)-каст; snprintf с размером -
	   без переполнения; лишний аргумент precent из форматной строки " " убран -
	   GCC ругался -Wformat-extra-args).                                      */
#if (CONFIG_BATTERY == 1)
	if(is_charging_active){
		snprintf((char*)str_lcd, sizeof(str_lcd), " ");
	}
	else{
		snprintf((char*)str_lcd, sizeof(str_lcd), "%d%%", (int)precent);
	}
#else
	snprintf((char*)str_lcd, sizeof(str_lcd), "%d%%", (int)precent);
#endif
	ui_set_label_text(ui_LabelPercent, (char*)str_lcd);
}

//===========================================================================================================================
/* Индикация заряда при ВЫКЛЮЧЕННОМ приборе (DisplayChargeIndicationTurnOff,
	  Avis DisplayChargeIndicationTurnOff): панель заголовка ui_PanelHeadEnter
	  БЕЗ кнопок - кнопки ui_LabelOk/ui_LabelBack скрыты, только текст.
	    ui_LabelHeadEnter - ЗАГОЛОВОК состояния: critical != 0 - «Низкий заряд
	                       батареи», иначе - «Зарядка»;
	    ui_LabelSetEnter  - ВСЕГДА текущий заряд (percent, "NN%"), крупным
	                       шрифтом 36.
	  Заряд (percent) - live-значение Battery_System (sensors_status.
	  battery_charge_percent, MAX17048). Вызывается из Menu_Draw() (case
	  SCREEN_CHARGE_CRITICAL/SCREEN_CHARGE_ON): функция снимает флаг видимости
	  ui_next_state.head_enter, а показывает панель общий ui_apply_visibility()
	  в конце Menu_Draw.
	  КОНТЕКСТ: поток LVGL Task (Menu_Draw). */
void LCD_ChargeIndication(uint8_t critical, uint16_t percent)
{
	/* Кнопки в этом окне не используются - только текст. */
	ui_set_obj_hidden(ui_LabelOk,   true);
	ui_set_obj_hidden(ui_LabelBack, true);
	/* Снять выделение разряда/подсветку, оставшиеся от окон ввода. */
	ui_set_label_selection(ui_LabelSetEnter, LV_LABEL_TEXT_SELECTION_OFF, LV_LABEL_TEXT_SELECTION_OFF);

	/* Заголовок: критический заряд либо «Зарядка». */
	ui_set_label_text(ui_LabelHeadEnter, (critical != 0u) ? _("Низкий заряд батареи")
	                                                     : _("Зарядка"));
	ui_set_obj_hidden(ui_LabelHeadEnter, false);

	/* Значение - ВСЕГДА текущий заряд ("NN%"), крупным шрифтом. */
	ui_set_obj_font(ui_LabelSetEnter, &ui_font_number36, LV_PART_MAIN);
	snprintf((char*)str_lcd, sizeof(str_lcd), "%u%%", (unsigned)percent);
	ui_set_label_text(ui_LabelSetEnter, (const char*)str_lcd);

	ui_set_obj_hidden(ui_LabelSetEnter, false);

	/* Выключенный прибор: все статусные иконки заголовка (их взводит
	   LCD_RadioIcon по битам ST_COMMON_BIT_TURN_ON_*) погашены. Макросы
	   SET_*(0) ставят ui_next_state.* = 1 = «скрыто». */
	SET_MIRAX(0);
	SET_LORA(0);
	SET_LORA_MESH(0);
	SET_WIFI(0);
	SET_GPS(0);
	SET_BLE(0);
	SET_EXCHANGE(0);
	SET_LTE_VEC(0);

	ui_next_state.head_enter = false;
}

//===========================================================================================================================
void LCD_DataTime(struct tm*tm_ptr, uint8_t rank, uint8_t state_flashing)
{
	/* str_lcd объявлен как uint8_t[30], отсюда (char*)-каст (как в
	   LCD_Battery) - иначе -Wpointer-sign; snprintf с sizeof + аргументы в
	   фактических диапазонах полей tm закрывают -Wformat-overflow и
	   -Wformat-truncation. Реальный вывод "31.12.2026 23:59" = 16 + '\0';
	   позиции символов для b_idx (мигание разряда) при этом не меняются. */
	snprintf((char*)str_lcd, sizeof(str_lcd), "%.2d.%.2d.%.4d %.2d:%.2d",
			(uint8_t)tm_ptr->tm_mday,
			(uint8_t)(tm_ptr->tm_mon + 1),
			(uint16_t)(tm_ptr->tm_year + 1900),
			(uint8_t)tm_ptr->tm_hour,
			(uint8_t)tm_ptr->tm_min);
	//-------------------------------
	int8_t b_idx = -1; // Индекс мигающего символа

	if (state_flashing) {
		switch(rank) {
			// ДЕНЬ (6-7)
			case 7: b_idx = 0; break; // Десятки дня
			case 6: b_idx = 1; break; // Единицы дня
			// МЕСЯЦ (4-5)
			case 5: b_idx = 3; break; // Десятки месяца
			case 4: b_idx = 4; break; // Единицы месяца
			// ГОД (0-3)
			case 3: b_idx = 6; break; // Тысячи года
			case 2: b_idx = 7; break; // Сотни года
			case 1: b_idx = 8; break; // Десятки года
			case 0: b_idx = 9; break; // Единицы года
			// ЧАСЫ (10-11)
			case 11: b_idx = 11; break; // Десятки часов (после пробела на 10-й позиции)
			case 10: b_idx = 12; break; // Единицы часов
			// МИНУТЫ (8-9)
			case 9: b_idx = 14; break; // Десятки минут (после двоеточия)
			case 8: b_idx = 15; break; // Единицы минут

			default: b_idx = -1; break;
		}
	}

	// Вызываем общую функцию (ОК - rank 12, Back - rank 13)
	ui_update_input_panel_head_enter((const char*)str_lcd, rank, b_idx, 12, 13, ROLLER_DATATIME);
}

//===========================================================================================================================
void LCD_Data(struct tm*tm_ptr, uint8_t rank, uint8_t state_flashing)
{
	/* (char*)-каст и snprintf - см. LCD_DataTime; поля tm в своих диапазонах. */
	snprintf((char*)str_lcd, sizeof(str_lcd), "%.2d.%.2d.%.4d",
			 (uint8_t)tm_ptr->tm_mday, (uint8_t)(tm_ptr->tm_mon + 1),
			 (uint16_t)(tm_ptr->tm_year + 1900));
	//-------------------------------
	int8_t b_idx = -1;
    if (state_flashing) {
        switch(rank) {
            case 7: b_idx = 0; break; // Десятки дня
            case 6: b_idx = 1; break; // Единицы дня
            case 5: b_idx = 3; break; // Десятки месяца
            case 4: b_idx = 4; break; // Единицы месяца
            case 3: b_idx = 6; break; // Тысячи года
            case 2: b_idx = 7; break; // Сотни года
            case 1: b_idx = 8; break; // Десятки года
            case 0: b_idx = 9; break; // Единицы года
            default: b_idx = -1; break;
        }
    }
    ui_update_input_panel_head_enter((const char*)str_lcd, rank, b_idx, 9, 8, ROLLER_DATA);
}

//===========================================================================================================================
void LCD_Time(struct tm*tm_ptr, uint8_t rank, uint8_t state_flashing)
{
	/* (char*)-каст и snprintf - см. LCD_DataTime; поля tm в своих диапазонах. */
	snprintf((char*)str_lcd, sizeof(str_lcd), "%.2d:%.2d",
			 (uint8_t)tm_ptr->tm_hour, (uint8_t)tm_ptr->tm_min);
    //-------------------------------
    int8_t b_idx = -1;
    if (state_flashing) {
        switch(rank) {
            case 11: b_idx = 0; break; // Десятки часов
            case 10: b_idx = 1; break; // Единицы часов
            case 9:  b_idx = 3; break; // Десятки минут
            case 8:  b_idx = 4; break; // Единицы минут
            default: b_idx = -1; break;
        }
    }
    // Кнопки OK/Back для времени (rank 12 и 13 или ваши значения)
    ui_update_input_panel_head_enter((const char*)str_lcd, rank, b_idx, 13, 12, ROLLER_TIME);
}

//===========================================================================================================================
// Отображение целого числа и мигание разрядом
void LCD_Digit_int_flashing_password(uint32_t data, uint8_t rank, uint8_t state_flashing)
{
    /* data - uint32_t: %u и (unsigned) (-Wformat), (char*)-каст потому что
       str_lcd это uint8_t[] (-Wpointer-sign). */
    snprintf((char*)str_lcd, sizeof(str_lcd), "%03u", (unsigned)data);
    //-------------------------------
	int8_t b_idx = (state_flashing && rank >= 2 && rank <= 4) ? (rank - 2) : -1;

	ui_update_input_panel_head_enter((const char*)str_lcd, rank, b_idx, 5, 6, ROLLER_PASSWORD);
}

//===========================================================================================================================
void LCD_TimeHead(struct tm*tm_ptr)
{
//	len_str = sprintf(str_lcd, "%.2d:%.2d", tm_ptr->tm_hour, tm_ptr->tm_min);
//	//-------------------------------
//	ui_set_label_text(ui_LabelTime, str_lcd);
//	memset(&str_lcd, 0, sizeof(str_lcd));
	//-------------------------------
}

//===========================================================================================================================
void LCD_CountdownSetTimer(uint32_t data, uint16_t roller)
{
	len_str = (uint8_t)snprintf((char*)str_lcd, sizeof(str_lcd), "%u", (unsigned)data);
	//-------------------------------
	ui_set_label_text(ui_LabelHeadEnter, _(text_labels[roller]));
	/* Вернуть крупный шрифт значения (окно MAC временно ставит 21). */
	ui_set_obj_font(ui_LabelSetEnter, &ui_font_number36, LV_PART_MAIN);
	ui_set_label_text(ui_LabelSetEnter, (const char*)str_lcd);
    ui_set_obj_hidden(ui_LabelOk,   true);
    ui_set_obj_hidden(ui_LabelBack, true);
	memset(str_lcd, 0, sizeof(str_lcd));
	//-------------------------------
	ui_next_state.head_enter = false;
	//-------------------------------
}

//===========================================================================================================================
void LCD_CountdownToSOS(uint32_t data, uint32_t state)
{
	uint32_t sec = (data + 999u) / 1000u;   /* остаток мс -> секунды */
	LCD_CountdownSetTimer(sec, (state != 0u) ? ROLLER_SOS_ON : ROLLER_SOS_OFF);
}

//===========================================================================================================================
void LCD_CountdownToShutdown(uint32_t data)
{
	LCD_CountdownSetTimer(data, ROLLER_TURN_OFF);
}

//===========================================================================================================================
void LCD_CountdownToWarm(uint32_t data)
{
//	LCD_CountdownSetTimer(data, ROLLER_WARM);
}

//===========================================================================================================================
void LCD_ToWarm(SNS_CFG *pSnsCfg, uint16_t num, uint8_t chan)
{
	switch(num)
	{
	case 0:
		SET_MIRAX(1);
		ui_next_state.bar_load = false;
		float time = 100 - (100.0/TIME_RTC_START) * TEST_TIMER_RUN_RTC(TIMER_RTC_WARM);
		ui_set_bar_value(ui_BarLoad, time, LV_ANIM_OFF);
		break;
	default:
	break;
	}
}

//===========================================================================================================================
void LCD_Firmware(void)
{
//	sprintf(str_lcd, _("Прошивка"));
//	ui_set_label_text(ui_LabelInfoStr, str_lcd);
//	ui_next_state.info_str = false;
}

#endif

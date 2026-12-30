/**
  ******************************************************************************
  * @file    Menu_vector.c
  * @brief ОСНОВА слоя меню: машина экранов + декодер жестов кнопок
  *
  *          Логика кнопок перенесена из Button_1/2/3_Menu (docs/Menu_vector_2.c)
  *          по смыслу, но БЕЗ блокирующих ожиданий и без графики:
  *            1) декодер жеста из button_count/button_flag (EXTI ставит флаг и
  *               обнуляет счёт, Timer_Tick_1ms() на TIM3 1 кГц инкрементирует -
  *               единица = 1 мс). LONG и SHORT_LONG срабатывают ПО ТАЙМЕРУ, пока
  *               кнопка ещё зажата (по ним стартует обратный отсчёт), после них
  *               отпускание подавляется (long_fired); SHORT выдаётся ОТЛОЖЕННО -
  *               через VECTOR_MENU_DOUBLE_MS после отпускания, если второй клик
  *               не пришёл (двойное не должно давать лишнее одиночное);
  *            2) любой жест перезапускает TIMER_RTC_MAIN_RESET - авто-возврат
  *               на SCREEN_MAIN;
  *            3) switch(menu_status.screen) - навигация: Button1 вход/назад,
  *               Button3 (левая) вверх/назад, Button2 (правая) вниз/вперёд; состав
  *               экранов и пунктов определит автор - пока каркас на имеющихся
  *               экранах SquareLine (см. menu_screens[]);
  *            3a) SCREEN_START - заставка/прогрев (указание автора): работает
  *               ТОЛЬКО выключение (LONG Button3 -> Menu_TurnOff, аналог Avis
  *               TurnOffSystem) и SOS (удержание Button1 3 с, button_sos ->
  *               Button_Sos); выход с экрана - по истечении TIMER_RTC_WARM
  *               (TIME_RTC_START, 60 с): sys_state.power = DEVICE_TURNED_ON и
  *               SCREEN_MEASURE. Авто-возврат на этом экране отключён.
  *               Включение и выключение прибора - ОДНА кнопка Button3:
  *               выключен -> Button_Run_Start (LONG), включён -> Menu_TurnOff;
  *            3b) Button3 SHORT_LONG на SCREEN_MEASURE - вход в SCREEN_MENU;
  *            4) Menu_Draw() - аналог DisplayIndication из Avis (не WEAK с
  *               коммита автора «up menu tft»): ЦЕЛИКОМ перерисовывает экран
  *               каждый проход - время, LCD_Fill_Template (поворот/язык/смена
  *               экрана), верхняя панель (LCD_Battery с фазой мигания),
  *               покранный switch (LCD_Menu/LCD_SubMenuInfo/LCD_SubMenuSetting),
  *               ui_apply_visibility. Хука «входа на экран» НЕ нужна
  *               (замечание автора п.1) - шаблон грузится внутри
  *               LCD_Fill_Template при смене menu_status.screen.
  *
  *          ОДНА ФИЗИЧЕСКАЯ КНОПКА - ДВЕ СТРУКТУРЫ (PB1): button1 (жесты
  *          навигации) и button_sos (SOS, свой порог 3 с). Декодер гасит только
  *          button1, button_sos продолжает считать, пока кнопка зажата. При
  *          включении/выключении и отмене отсчёта обе гасятся
  *          Menu_ResetButtons(), чтобы не остались «призрачные» жесты/SOS.
  *
  *          КОНТЕКСТ (замечание автора п.5 - по образцу
  *          indication_task_function из Avis_main.c): Menu_Init() - Measure
  *          Task (Vector_Run_Pre_Init, один раз); Vector_Run_Indication() -
  *          поток LVGL Task (main_vector.c) по timer.flag_100ms (100 мс),
  *          внутри по sys_state.power -> Menu_Run(). В Measure Task меню НЕ живёт.
  *          Из ISR не вызывать (тут таймеры прибора и SaveConfig).
  *
  *           (замечание автора п.3): приоритет жестов ПОСТОЯННЫЙ -
  *          Button1 > Button2 > Button3 (внутри кнопки LONG > SHORT >
  *          DOUBLE), единая цепочка else-if на экран начинается с g1.
  ******************************************************************************
  */
/* Инклуды проекта - В ОДНОМ МЕСТЕ (main_vector.h): кнопки button1..3
   (stm32u5xx_it.h), время VTICK_ и GetTick (vector_tick.h/vector_macros.h),
   лог, Alert_vector.h (AlertSeq_PowerOn - сценарий включения прибора), экран LCD_Init/backlight_set/
   LCD_* (TFT.h/LCD_platform.h/TFT_indicator.h при CONFIG_TYPE_LCD_TFT).   */
#include "main_vector.h"

#if CONFIG_DISPLAY

time_t  tmp_current = 0; // Время текущее

volatile menu_status_t menu_status = {0};

/* Фаза мигания индикации (Avis state_flashing_system): Menu_Draw инвертирует
   её раз в секунду по TIMER_RTC_DISP_FLASHING_CHARGE. Сейчас фазу ест
   LCD_Battery («зарядка»), дальше - ротация ошибок LCD_UpdateErrorDisplay. */
static uint8_t state_flashing_system = 0;

/* Настройка даты/времени (SCREEN_SETTING_DATE / SCREEN_SETTING_TIME):
   редактируемая копия времени прибора и текущий разряд. Общая нумерация:
   0..3 год, 4..5 месяц, 6..7 день, 8..9 минуты, 10..11 часы; служебные:
   дата - 8 Back / 9 Ok, время - 12 Back / 13 Ok. КОНТЕКСТ: поток LVGL Task. */
static struct tm s_dt_tm;
static uint8_t   s_dt_rank = 0u;

/* Выбор языка (SCREEN_SETTING_LANGUAGE): выбранный язык (RUS/EN) и позиция
    курсора (0 - значение языка, 1 - «Сохранить», 2 - «Отмена»).
    КОНТЕКСТ: поток LVGL Task. */
static uint8_t   s_lang_sel  = 0u;
static uint8_t   s_lang_rank = 0u;

/* Ввод пароля для входа в SCREEN_SETTING (по образцу Avis):
    password_set[0] — набранное число (3 разряда: 100, 10, 1);
    password_rank — текущий разряд (0 = сотни, 1 = десятки, 2 = единицы);
    3 = «Подтвердить», 4 = «Отмена».
    КОНТЕКСТ: поток LVGL Task (menu_navigate). */
#define PASSWORD_ON (1)
#if (PASSWORD_ON == 1)
static uint16_t  s_pwd_set[2] = {0, 0};
static uint8_t   s_pwd_rank = 0u;
static uint8_t   s_pwd_num  = 0u;
#endif

/* Тайминги кнопок (мс; button_count считает TIM3 1 кГц = мс). */
#define BUTTON_PRESS_SHORT  ((uint32_t)VECTOR_MENU_PRESS_SHORT_MS)
#define BUTTON_PRESS_LONG   ((uint32_t)VECTOR_MENU_PRESS_LONG_MS)
#define TIME_DOUBLE_CLICK   ((uint32_t)VECTOR_MENU_DOUBLE_MS)
/* Период опроса меню (Menu_Run по timer.flag_100ms): компенсирует квантование
   начала нажатия и окна DOUBLE, иначе настоящий двойной клик с паузой
   250-400 мс распадался бы на два одиночных. */
#define MENU_POLL_MS        ((uint32_t)VECTOR_MENU_POLL_MS)
/* SOS: удержание button_sos (ВТОРАЯ структура на ту же PB1, что и button1:
   stm32u5xx_it.c ставит его флаги вместе с button1, счётчик инкрементирует
   Timer_Tick_1ms) дольше обычного LONG, поэтому SOS не спорит с жестами меню
   (Avis: BUTTON_PRESS_LONG_SOS). */
#define BUTTON_PRESS_SOS    ((uint32_t)VECTOR_MENU_PRESS_SOS_MS)

/* ui_lv_init() (lv_init + lv_display_create + lv_i18n + ui_init + экраны
   SquareLine) выполняется ОДИН РАЗ и ДО ПОТОКОВ - в конце
   Vector_Run_Pre_Init() (main_vector.c). Порядок стандартный паттерн (указание
   автора): «сначала инициализация ui, потом потоки, а инициализация экрана -
   во время включения по кнопке». Иначе TFT_Init() -> TFT_Rotation() ->
   lv_obj_invalidate(lv_scr_act()) отрабатывал по NULL (дисплей LVGL ещё не
   создан) и давал hard fault. Повторно звать ui_lv_init() нельзя: lv_init()
   в LVGL 9 от повтора защищён, а lv_display_create()/ui_init() создали бы
   второй дисплей и второй комплект экранов. Программное выключение
   (Menu_TurnOff -> LCD_DeInit) гасит только панель - объекты LVGL живут в
   RAM, поэтому при следующем включении достаточно TFT_Init + полная
   перерисовка (см. Button_Run_Start).                                     */

/* Скролл пунктов меню: заглушка на VECTOR_MENU_ITEMS пунктов. Когда автор
   определит состав меню - заменить длину на фактическую для каждого экрана
   (в Avis: scroll_down(state_menu, 4) / (state_submenu, info_total_pages)). */
#define MENU_ITEMS_COUNT    ((uint8_t)VECTOR_MENU_ITEMS)

/* Страницы экрана измерений: сколько их и что на каждой - решает слой индикации
   (таблица meas_pages[] в TFT_indicator.c, отрисовка LCD_MeasureScreen). Число
   страниц = VECTOR_MEASURE_PAGES (vector_config.h): оно же - предел скролла
   state_menu в menu_navigate() и размер meas_pages[] (совпадение проверяет
   статический ассерт там же). Без экрана листать нечего (как MENU_INFO_PAGES). */
#if (CONFIG_TYPE_LCD_TFT != 0)
#define MEASURE_PAGES_COUNT ((uint8_t)VECTOR_MEASURE_PAGES)
#else
#define MEASURE_PAGES_COUNT (1u)
#endif

/* Номера особых страниц meas_pages[] (TFT_indicator.c, порядок задан автором):
   5 и 6 - ОДНА страница «Сообщения» (голосовые | чат), различаются только
   подсветкой; 7 - страница ошибок, в КОЛЬЦО СКРОЛЛА НЕ ВХОДИТ (открывается
   только g2 SHORT_LONG). Кольцо листания - 0..VECTOR_MEASURE_PAGES-2.       */
#define MEAS_PAGE_VOICE     ((uint8_t)5)
#define MEAS_PAGE_CHAT      ((uint8_t)6)
#define MEAS_PAGE_ERR       ((uint8_t)7)

/* Число страниц/строк подэкранов меню определяет слой индикации
   (TFT_indicator): info_total_pages считает LCD_SubMenuInfo по числу строк,
   строки настроек - Panel1..3 (LCD_SubMenuSetting). Без экрана листать нечего. */
#if (CONFIG_TYPE_LCD_TFT != 0)
#define MENU_INFO_PAGES     (lcd_sys.total_info_pages)
#define MENU_SETTING_ROWS   ((lcd_sys.total_setting_rows != 0u) ? lcd_sys.total_setting_rows : 1u)
#define MENU_CONNECT_ROWS   (4u)
/* Строк в списке устройств выбранного типа: считает и публикует
   LCD_SubMenuDeviceList (lcd_sys.total_device_rows, аналог total_info_pages).
   До первой отрисовки списка значение 0 - считаем за 1 (листать нечего). */
#define MENU_DEVICE_ROWS    ((lcd_sys.total_device_rows != 0u) ? lcd_sys.total_device_rows : 1u)
/* Страниц списка сообщений сервера (чат, LCD_SubMenuChat): публикует отрисовка
   в lcd_sys.total_chat_pages (аналог total_info_pages). */
#define MENU_CHAT_PAGES     ((lcd_sys.total_chat_pages != 0u) ? lcd_sys.total_chat_pages : 1u)
#else
#define MENU_INFO_PAGES     (1u)
#define MENU_SETTING_ROWS   (1u)
#define MENU_CONNECT_ROWS   (1u)
#define MENU_DEVICE_ROWS    (1u)
#define MENU_CHAT_PAGES     (1u)
#endif

/* Состояние декодера ОДНОЙ кнопки (владелец - Menu_Run, поток LVGL Task).
   В Avis аналогичное жило в полях Button_variables (last_short_click_time);
   у нас структура кнопки общая с ISR, поэтому декодер держит своё состояние
   отдельно - по индексу кнопки 0..2 (Button1..Button3).

   ПОЧЕМУ ТАК (опрос Menu_Run - раз в 100 мс):
     button_count идёт 1:1 мс (TIM3), поэтому начало нажатия восстанавливается
     точно как now - button_count (на отпускании счётчик заморожен и равен
     длительности); сам now квантуется 100-мс периодом, отсюда MENU_POLL_MS
     в окне DOUBLE.
     press_start_ms  - начало текущего/последнего нажатия;
     pending_short_ms- момент завершения ПЕРВОГО клика: !=0 - ждём второй,
                       SHORT ещё не выдан (отложенный SHORT);
     press_active    - фронт нажатия уже обработан (сброс long_fired);
     double_armed    - второй клик начался внутри окна DOUBLE (его отпускание
                       даст DOUBLE даже если окно успело истечь, пока он зажат);
     long_fired      - LONG/SHORT_LONG выдан по таймеру: отпускание этой кнопки
                       подавляется и НЕ заряжает pending_short_ms.            */
static uint32_t press_start_ms[3]   = {0u, 0u, 0u};
static uint32_t pending_short_ms[3] = {0u, 0u, 0u};
static uint8_t  press_active[3]     = {0u, 0u, 0u};
static uint8_t  double_armed[3]     = {0u, 0u, 0u};
static uint8_t  long_fired[3]       = {0u, 0u, 0u};

/* ============================================================================
 *                              служебные
 * ============================================================================ */

/* Циклический шаг значения по диапазону [base .. base+count-1]:
   dir > 0 - инкремент (последний -> base), dir < 0 - декремент (base ->
   последний). count - ЧИСЛО элементов диапазона (не последний индекс).
   Возврат - новое значение (cur, если элементов 0 или 1). КОНТЕКСТ: поток. */
static uint8_t menu_step(uint8_t cur, uint8_t base, uint8_t count, int8_t dir)
{
  uint8_t last;

  if (count < 2u) { return cur; }
  last = (uint8_t)(base + count - 1u);

  if (dir > 0)
  {
    return (uint8_t)((cur >= last) ? base : (cur + 1u));
  }
  return (uint8_t)((cur <= base) ? last : (cur - 1u));
}

/* DOUBLE без отдельного спецдействия на текущем экране = обычный SHORT
   (требование автора): двойное нажатие не должно проглатываться впустую.
   Когда для экрана появится своё действие DOUBLE, его ветка ставится в
   menu_navigate() ДО этой нормализации.                                    */
static uint8_t menu_as_short(uint8_t gest)
{
  return (gest == (uint8_t)GEST_DOUBLE) ? (uint8_t)GEST_SHORT : gest;
}

/* MAC пригоден для окна подтверждения: адрес НЕ заполнен целиком нулями
   (00:00:00:00:00:00 - данные не готовы) и НЕ заполнен целиком 0xFF
   (FF:FF:FF:FF:FF:FF - стёртая flash/broadcast). Возврат: 1 - валиден,
   0 - окно открывать/сохранять нельзя. КОНТЕКСТ: поток LVGL Task.       */
static uint8_t mac_is_valid(const uint8_t mac[6])
{
  uint8_t all_zero = 1u;
  uint8_t all_ff   = 1u;

  for (uint8_t i = 0u; i < 6u; i++)
  {
    if (mac[i] != 0x00u) { all_zero = 0u; }
    if (mac[i] != 0xFFu) { all_ff   = 0u; }
  }
  return (uint8_t)((all_zero == 0u) && (all_ff == 0u));
}

/* ============================================================================
 *                НАСТРОЙКА ДАТЫ И ВРЕМЕНИ (по образцу Avis)
 *  Перенос Setting_data_time/Setting_data_time_dec из
 *  docs/Avis_Menu_Functionality.c.md: rank - разряд числа в строке
 *  «ДД.ММ.ГГГГ ЧЧ:ММ» (0..3 год, 4..5 месяц, 6..7 день, 8..9 минуты,
 *  10..11 часы). Работаем с копией struct tm, без блокировок и аллокаций.
 *  КОНТЕКСТ: поток LVGL Task (menu_navigate).
 * ============================================================================ */

/* Число дней в месяце mon (0..11) с учётом високосного года. */
static uint8_t dt_days_in_month(int mon, int year)
{
  static const uint8_t days[12] = {31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u};
  int real_year = year + 1900;

  if ((mon < 0) || (mon > 11)) { return 31u; }
  if (mon == 1)
  {
    if (((real_year % 4 == 0) && (real_year % 100 != 0)) || (real_year % 400 == 0))
    {
      return 29u;
    }
  }
  return days[mon];
}

/* Нормализация даты: день не больше числа дней в месяце, секунды 0. */
static void dt_normalize(struct tm *tm)
{
  uint8_t max_d = dt_days_in_month(tm->tm_mon, tm->tm_year);

  if (tm->tm_mday > (int)max_d) { tm->tm_mday = (int)max_d; }
  if (tm->tm_mday < 1)          { tm->tm_mday = 1; }
  tm->tm_sec = 0;
}

/* Инкремент разряда rank (0..11) - перенос Setting_data_time. */
static void dt_inc(struct tm *tm, uint8_t rank)
{
  int year = tm->tm_year;
  int mon  = tm->tm_mon;
  int day  = tm->tm_mday;
  int hour = tm->tm_hour;
  int min  = tm->tm_min;

  switch (rank)
  {
  case 0:  year = (year / 10) * 10 + (year + 1) % 10; break;
  case 1:  year = (year / 100) * 100 + ((year / 10 + 1) % 10) * 10 + (year % 10); break;
  case 2:  year = (year / 1000) * 1000 + ((year / 100 + 1) % 10) * 100 + (year % 100); break;
  case 3:  year = ((year / 1000 + 1) % 3) * 1000 + (year % 1000); break;   /* 2000..2999 */
  case 4:
  {
    int h_mon = mon + 1;
    h_mon = (h_mon / 10) * 10 + (h_mon % 10 + 1);
    if ((h_mon % 10) == 0) { h_mon -= 10; }
    if (h_mon > 12)        { h_mon = 1; }
    mon = h_mon - 1;
    break;
  }
  case 5:
  {
    int h_mon = mon + 1;
    h_mon = (h_mon > 10) ? (h_mon - 10) : (h_mon + 10);
    if (h_mon > 12) { h_mon %= 10; }
    if (h_mon == 0) { h_mon = 1; }
    mon = h_mon - 1;
    break;
  }
  case 6:
    day = (day / 10) * 10 + (day % 10 + 1);
    if ((day % 10) == 0) { day -= 10; }
    if (day > 31)        { day = 1; }
    if (day == 0)        { day = 1; }
    break;
  case 7:
    day = day + 10;
    if (day > 31) { day %= 10; }
    if (day == 0) { day = 1; }
    break;
  case 8:  min = (min / 10) * 10 + (min + 1) % 10; break;
  case 9:  min = (min + 10) % 60; break;
  case 10: hour = (hour / 10) * 10 + (hour + 1) % 10; if (hour >= 24) { hour %= 10; } break;
  case 11: hour = hour + 10; if (hour >= 24) { hour %= 10; } break;
  default: break;
  }

  tm->tm_year = year;
  tm->tm_mon  = mon;
  tm->tm_mday = day;
  tm->tm_hour = hour;
  tm->tm_min  = min;
  tm->tm_sec  = 0;
  dt_normalize(tm);
}

/* Вход в настройку даты/времени: копия текущего времени прибора, разряд 0.
   КОНТЕКСТ: поток LVGL Task (menu_navigate -> SCREEN_SETTING).           */
static void setting_datetime_enter(uint8_t rank_start, uint8_t screen)
{
  time_t now = (time_t)(Sns_Cfg_struct.Working_data.working_hours +
                        Sns_Cfg_struct.Working_data.working_hours_offset);
  struct tm *p = gmtime(&now);

  if (p != NULL) { s_dt_tm = *p; }
  else           { memset(&s_dt_tm, 0, sizeof(s_dt_tm)); }
  s_dt_rank = rank_start;
  Menu_GoTo(screen);
}

/* Сохранить отредактированные дату/время: рабочие часы = t - сдвиг пояса;
   dirty_data -> SaveConfig при возврате на главный экран (Avis).
   КОНТЕКСТ: поток LVGL Task (menu_navigate -> SCREEN_SETTING_DATE/TIME). */
static void setting_datetime_save(void)
{
  time_t t = mktime(&s_dt_tm);

  if (t == (time_t)-1) { return; }
  Sns_Cfg_struct.Working_data.working_hours =
      (uint32_t)(t - (time_t)Sns_Cfg_struct.Working_data.working_hours_offset);
  menu_status.dirty_data = 1u;
}

/* Вход в выбор языка: текущий язык из конфига, позиция - поле языка.
    КОНТЕКСТ: поток LVGL Task (menu_navigate -> SCREEN_SETTING).           */
static void setting_language_enter(void)
{
  s_lang_sel  = (uint8_t)Sns_Cfg_struct.application_language;
  s_lang_rank = 0u;
  Menu_GoTo((uint8_t)SCREEN_SETTING_LANGUAGE);
}

/* ============================================================================
 *                              ВВОД ПАРОЛЯ (по образцу Avis)
 * ============================================================================ */

/* Инициализация ввода пароля: обнуляем набранное число, разряд 2 (сотни).
    КОНТЕКСТ: поток LVGL Task (menu_navigate -> SCREEN_SETTING).           */
#if (PASSWORD_ON == 1)
static void setting_password_enter(uint8_t num)
{
	s_pwd_num = num;
	s_pwd_rank  = 0u;   /* начинаем с разряда сотен */
	Menu_GoTo((uint8_t)SCREEN_SETTING_PASSWORD);
}

/* Инкремент текущего разряда пароля (Avis: Enter_password).
    КОНТЕКСТ: поток LVGL Task (menu_navigate -> SCREEN_SETTING_PASSWORD).  */
static void setting_password_inc(void)
{
  uint16_t delpassword;
  uint16_t count_dec;

  if (s_pwd_rank == 0u)
  {
    delpassword = 100u;
    count_dec = s_pwd_set[s_pwd_num];
  }
  else if (s_pwd_rank == 1u)
  {
    delpassword = 10u;
    count_dec = s_pwd_set[s_pwd_num] % 100u;
  }
  else /* s_pwd_rank == 3u */
  {
    delpassword = 1u;
    count_dec = s_pwd_set[s_pwd_num] % 10u;
  }

  /* Инкремент текущего разряда (0..9 -> 0) */
  count_dec = (count_dec / delpassword) + 1u;
  if (count_dec > 9u){
	  s_pwd_set[s_pwd_num] -= 9*delpassword;
  }
  else{
	  s_pwd_set[s_pwd_num] += 1*delpassword;
  }
}

/* Проверка набранного пароля: возвращает 1 если совпало с PASSWORD_SETTING_VAL.
    КОНТЕКСТ: поток LVGL Task.                                             */
static uint16_t setting_password_check(uint8_t num)
{
  return (s_pwd_set[num]);
}

/* Получить текущий разряд пароля (для отображения мигания).
    Возврат: 0..2 = разряды числа, 3 = «Подтвердить», 4 = «Отмена».       */
static uint8_t setting_password_get_rank(void)
{
	return s_pwd_rank;
}
#endif

/* Подтвердить выбор языка (кнопка «Сохранить»): запись в конфиг и
   dirty_data -> SaveConfig при возврате на главный экран.
   КОНТЕКСТ: поток LVGL Task (menu_navigate -> SCREEN_SETTING_LANGUAGE).  */
static void setting_language_save(void)
{
  Sns_Cfg_struct.application_language = (APPLICATIONLANGUAGE)s_lang_sel;
  menu_status.dirty_data = 1u;
}

/* Страница экрана измерений доступна в текущей сборке? Набор зависит от
   CONFIG_*: голосовые сообщения (стр. 5) есть только с CONFIG_G4, чат
   (стр. 6) - всегда; страница ошибок (стр. 7) в кольцо скролла не входит
   (открывается отдельным жестом g2 SHORT_LONG).                            */
static uint8_t meas_page_enabled(uint8_t page)
{
  if (page >= MEASURE_PAGES_COUNT) { return 0u; }
  if (page == MEAS_PAGE_ERR)       { return 0u; }
#if !CONFIG_G4
  if (page == MEAS_PAGE_VOICE)     { return 0u; }
#endif
  return 1u;
}

/* Шаг по кольцу страниц экрана измерений с пропуском недоступных: dir>0 -
   вниз, dir<0 - вверх. Кольцо - 0..MEASURE_PAGES_COUNT-2 (стр. ошибок не
   входит); из стр. 7 «вниз» попадаем на 0, «вверх» - на последнюю страницу
   кольца. Первый/последний элементы обрабатываются как обычно (модуль), при
   одной доступной странице или отсутствии доступных возвращаем cur - без
   зацикливания. КОНТЕКСТ: поток LVGL Task (menu_navigate).                  */
static uint8_t meas_page_step(uint8_t cur, int8_t dir)
{
  uint8_t ring;
  uint8_t p;
  uint8_t n;

  if (MEASURE_PAGES_COUNT < 2u) { return 0u; }
  ring = (uint8_t)(MEASURE_PAGES_COUNT - 1u);      /* 0..ring-1 - кольцо      */

  /* из страницы ошибок (вне кольца) - на ближайший край кольца */
  if (cur < ring)
  {
    p = cur;
  }
  else
  {
    p = (dir > 0) ? (uint8_t)(ring - 1u) : 0u;
  }

  for (n = 0u; n < ring; n++)
  {
    p = (dir > 0) ? (uint8_t)((p + 1u) % ring)
                  : (uint8_t)((p == 0u) ? (ring - 1u) : (p - 1u));
    if (meas_page_enabled(p) != 0u)
    {
      return p;
    }
  }
  return cur;     /* ни одной доступной страницы - остаёмся на месте */
}

/* Аналог DisplayIndication из Avis: ЦЕЛИКОМ обновляет экран каждый проход.
   КОНТЕКСТ: поток LVGL Task (Menu_Run зовёт каждые 100 мс, Menu_GoTo - сразу
   при переходе) - все вызовы LVGL из одного потока. Шаги стандартный паттерн:
   время -> шаблон (поворот/язык/смена экрана) -> верхняя панель (батарея с
   фазой мигания) -> текущий экран (меню/инфо/настройки) -> видимость иконок.
   Экран измерений (SCREEN_MEASURE) рисует LCD_MeasureScreen() - TFT_indicator.c,
   строку ошибок ротует LCD_UpdateErrorDisplay() (текст - current_error_text,
   его же печатает режим MEAS_ERR). Дальше сюда встанут: иконки статусов
   (SET_GPS/BLE/LORA... по ST_COMMON_BIT_TURN_ON_*) и экраны сообщений (автор). */
void Menu_Draw(void)
{
  /* Текущее время прибора (автор): секунды RTC + сдвиг часового пояса. */
	tmp_current = (time_t)(Sns_Cfg_struct.Working_data.working_hours +
			Sns_Cfg_struct.Working_data.working_hours_offset);

#if (CONFIG_TYPE_LCD_TFT != 0)
  if (LCD_Get_flag_init() == 0u)
  {
    return;    /* панель не инициализирована (прибор выключен) - рисовать не на чем */
  }

  /* Шаблон экрана: поворот по акселерометру, язык, смена экрана по таблице
     scr_map (IS_STATE_SCREEN() - зеркало menu_status.screen из Menu_GoTo). */
  LCD_Fill_Template(&Sns_Cfg_struct);

  /* Фаза мигания: инверсия раз в секунду (RTC-таймер взведён в Menu_Init). */
  if (TEST_TIMER_RTC(TIMER_RTC_DISP_FLASHING_CHARGE))
  {
    RESET_TIMER_RTC(TIMER_RTC_DISP_FLASHING_CHARGE);
    START_TIMER_RTC(TIMER_RTC_DISP_FLASHING_CHARGE, TIME_RTC_DISP_FLASHING_CHARGE);
    state_flashing_system = (uint8_t)!state_flashing_system;
  }
  /* Верхняя панель (top layer): заряд батареи, % и анимация зарядки. */
  LCD_Battery(sensors_status.battery_charge_percent, state_flashing_system);

  /* Иконка радиомодуля (ui_ImageLora): картинка - по конфигурации сборки
     (CONFIG_LORA / CONFIG_G4 / CONFIG_NBIOT), видимость - по битам
     ST_COMMON_BIT_TURN_ON_* в Config_common.State. Как в Avis
     DisplayIndication: статусные иконки выставляются ПОСЛЕ LCD_Fill_Template
     (его LCD_Image_SET(0) гасит все) и ДО ui_apply_visibility().        */
  LCD_RadioIcon();

  /* Строка ошибок (в Avis - в DisplayIndication, каждый проход): хэш изменился
     -> пересборка очереди, фаза мигания -> ротация текста, результат -
     current_error_text[] (его печатает режим MEAS_ERR экрана измерений).
     Дёшево: LCD_CalculateErrorHash() - одно сравнение маски StateErr, очередь
     пересобирается только когда она реально изменилась. ui_next_state.info_str
     функция тоже ставит, но сейчас его никто не читает (ui_apply_visibility()
     работает только с иконками), т.е. на картинку вызов не влияет. Зовём ДО
     отрисовки экрана, чтобы текст ошибки и страница измерений попали в один
     кадр.                                                                 */
  LCD_UpdateErrorDisplay(&Sns_Cfg_struct, state_flashing_system);

  /* Покранная отрисовка (Avis: switch(IS_STATE_SCREEN()) в DisplayIndication). */
  switch (IS_STATE_SCREEN())
  {
    /* Заставка/прогрев: ui_ScreenStart пустой (только фон темы), картинку
       делает LCD_ToWarm() - num = 0 показывает логотип (SET_MIRAX), как
       Warm_Screen_statuses case 0 в Avis. Прочие num (общая информация,
       автокалибровка, тест) - задел автора: в VECTOR пока нет ни каналов
       SNS_CFG.Sensor[], ни калибровки. Обратный отсчёт до конца прогрева
       (LCD_CountdownToWarm) не выводится: на экране Start нет ни лейбла, ни
       панели - добавить их нужно в SquareLine (автор).                    */
    case SCREEN_START:
    	LCD_ToWarm(&Sns_Cfg_struct, 0u, 0u);
    	break;
    /* Экран измерений: страница state_menu -> режимы обеих панелей и их данные
       (таблицы meas_pages[]/meas_layout[], форматирование и раскладка - в
       TFT_indicator.c). Геометрию LCD_Measure() ставит только при смене
       режима/пересоздании экрана, тексты - через «умные» ui_set_*: кадр не
       инвалидируется, если значение не изменилось.                         */
    case SCREEN_MEASURE:
    	LCD_MeasureScreen(menu_status.state_menu);
    	break;
    case SCREEN_MENU:
    	LCD_Menu(menu_status.state_menu);
    	break;
    case SCREEN_INFO_DEVICE:
    	LCD_SubMenuInfo(&Sns_Cfg_struct, menu_status.state_submenu);
    	break;
    case SCREEN_SETTING:
    	LCD_SubMenuSetting(&Sns_Cfg_struct, menu_status.state_submenu);
    	break;
    case SCREEN_TEXT_MESSAGE:
    	/* Список текстовых сообщений сервера (чат): «время: текст», каждое
    	   сообщение с новой строки. num - страница (state_submenu). */
    	LCD_SubMenuChat(&Sns_Cfg_struct, menu_status.state_submenu);
    	break;
    case SCREEN_VOICE_MESSAGE:
    	/* Голосовые сообщения - задел автора (экран-заглушка). */
    	LCD_SubMenuVoice(menu_status.state_submenu);
    	break;
    case SCREEN_SETTING_DATE:
    	/* Всплывающее окно настройки ДАТЫ (панель ввода на top layer): разряды
    	   0..7, 8 - «Отмена» (Back), 9 - Ok; разряд мигает по фазе
    	   state_flashing_system (инверсия раз в секунду). */
    	LCD_Data(&s_dt_tm, s_dt_rank, state_flashing_system);
    	break;
    case SCREEN_SETTING_TIME:
    	/* Всплывающее окно настройки ВРЕМЕНИ: разряды 8..11, 12 - «Отмена»
    	   (Back), 13 - Ok. */
    	LCD_Time(&s_dt_tm, s_dt_rank, state_flashing_system);
    	break;
    case SCREEN_SETTING_LANGUAGE:
     	/* Всплывающее окно выбора языка: подсвечена текущая позиция (значение/
     	   «Сохранить»/«Отмена»), без мигания. */
     	LCD_Language(s_lang_sel, s_lang_rank);
     	break;
#if (PASSWORD_ON == 1)
    case SCREEN_SETTING_PASSWORD:
     	/* Всплывающее окно ввода пароля: разряды 0..2 (мигают по фазе),
     	   3 - «Подтвердить» (Ok), 4 - «Отмена» (Back).                  */
     	LCD_Password(s_pwd_set[s_pwd_num], setting_password_get_rank(), state_flashing_system);
     	break;
#endif
    case SCREEN_CONNECT_DEVICE:
    	LCD_SubMenuConnect(&Sns_Cfg_struct, menu_status.state_submenu);
    	break;
    case SCREEN_CONNECT_DEVICE_LIST:
    	LCD_SubMenuDeviceList(menu_status.connect_dev, menu_status.state_submenu);
    	break;
    case SCREEN_CONNECT_DEVICE_MAC:
    	/* Всплывающее окно MAC (панель ввода на top layer) поверх экрана
    	   заставки, без фона-списка. state_submenu - выбор кнопки. */
    	LCD_MacInput(menu_status.state_submenu);
    	break;
    case SCREEN_COUNTDOWN_SHUTDOWN:
    case SCREEN_COUNTDOWN_IMIT:
    	LCD_CountdownToShutdown(((uint32_t)TEST_TIMER_RUN(TIMER_SHUTDOWN) + 999u) / 1000u);
    	break;
    case SCREEN_COUNTDOWN_SOS:
    	LCD_CountdownToSOS(((uint32_t)TEST_TIMER_RUN(TIMER_PRESS_SOS) + 999u) / 1000u, TEST_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_SOS));
    	break;
    case SCREEN_CHARGE_CRITICAL:
    	/* Заряд при ВЫКЛЮЧЕННОМ приборе: критический заряд - панель заголовка
    	   ui_PanelHeadEnter БЕЗ кнопок, ui_LabelHeadEnter «Низкий заряд батареи»,
    	   ui_LabelSetEnter - текущее значение заряда
    	   (DisplayChargeIndicationTurnOff -> Menu_GoTo).                      */
    	LCD_ChargeIndication(1u, sensors_status.battery_charge_percent);
    	break;
    case SCREEN_CHARGE_ON:
    	/* Заряд при ВЫКЛЮЧЕННОМ приборе: идёт зарядка - ui_LabelHeadEnter
    	   «Зарядка», ui_LabelSetEnter - текущее значение заряда.             */
    	LCD_ChargeIndication(0u, sensors_status.battery_charge_percent);
    	break;
    default:   /* START/CONNECT/MESSAGE - экраны автора (ждут отрисовку) */
      break;
  }

  ui_apply_visibility();
  /* LCD_UpdateScreen() в этом проекте - пустышка ((void)0, см. TFT.h):
   * кадр уезжает на панель из lv_timer_handler() потока LVGL Task (my_flush_cb -> TFT_FlushBuffer),
     принудительно «обновлять экран» после отрисовки не нужно.             */
  LCD_UpdateScreen();
#endif /* CONFIG_TYPE_LCD_TFT */
}

/* ============================================================================
 *                          переходы между экранами
 * ============================================================================ */

/* Перейти на экран: только состояние/счётчики/лог. Отрисовку (включая
   lv_screen_load при смене screen) делает Menu_Draw() в следующем цикле -
   стандартный паттерн, где DisplayIndication/LCD_Fill_Template перерисовывает всё
   каждый проход (замечание автора п.1). КОНТЕКСТ: поток LVGL Task.    */
void Menu_GoTo(uint8_t screen)
{
  if (screen >= (uint8_t)SCREEN_COUNT)
  {
    return;
  }
  if (menu_status.screen == screen)
  {
    return;
  }
  menu_status.screen_prev     = menu_status.screen;
  menu_status.screen          = screen;
  /* Экран «Сообщения» (чат): вход СНИМАЕТ статус ALERT_MESSAGE и помечает LoRa
     на отправку MsgAck - «сбрасывается только когда заходим в чат» (требование
     автора). Записи кольца остаются видимыми на экране (LCD_SubMenuChat).   */
  if (screen == (uint8_t)SCREEN_TEXT_MESSAGE)
  {
    Alert_MessageMarkRead();
  }
  menu_status.state_submenu   = 0u;
  menu_status.screen_since_ms = VTICK_MS();
  menu_status.cnt_screens++;
  /* state_menu - ОДНО поле на две сущности (экономия памяти, структура для
     Expressions не меняется): страница измерений и курсор меню. При ЛЮБОМ
     переходе между SCREEN_MEASURE и SCREEN_MENU сбрасываем его в 0, чтобы
     номер страницы не наследовался курсором меню и наоборот. Возврат из
     INFO/SETTING в MENU курсор сохраняет - это не переход MEASURE<->MENU. */
  if ((screen == (uint8_t)SCREEN_MEASURE) ||
      ((screen == (uint8_t)SCREEN_MENU) &&
       (menu_status.screen_prev == (uint8_t)SCREEN_MEASURE)))
  {
    menu_status.state_menu = 0u;
  }
  /* Зеркало для слоя индикации: LCD_Fill_Template выбирает экран по
     IS_STATE_SCREEN() (Avis: TO_GO_STATE_SCREEN в Button_*_Menu).       */
  TO_GO_STATE_SCREEN(screen);

  Menu_Draw();
}

/* Забрать готовый жест кнопки (1..3). Возврат: gesture_t, GEST_NONE если
   жеста нет; прочитанный жест гасится. КОНТЕКСТ: поток.                    */
uint8_t Menu_Gesture(uint8_t button)
{
  uint8_t g;

  if ((button < 1u) || (button > 3u))
  {
    return (uint8_t)GEST_NONE;
  }
  g = menu_status.gestures[button - 1u];
  menu_status.gestures[button - 1u] = (uint8_t)GEST_NONE;
  return g;
}

/* Положить жест (если слот занят прежним жестом - новый побеждает: события
   редкие, а протухший жест хуже потерянного).                              */
static void set_gesture(uint8_t idx, uint8_t gest)
{
  menu_status.gestures[idx] = gest;
  menu_status.cnt_gestures[idx]++;
  menu_status.last_gesture_ms = VTICK_MS();
}

/* Начало нажатия по счётчику: на отпускании button_count заморожен и равен
   длительности нажатия, поэтому начало = now - count (погрешность - только
   квантование now периодом опроса меню). Защита от unsigned-underflow в первые
   миллисекунды после старта (now < count). КОНТЕКСТ: поток.                   */
static uint32_t press_start_of(uint32_t now, uint32_t count)
{
  return (count <= now) ? (now - count) : 0u;
}

/* ============================================================================
 *                      ДЕКОДЕР ЖЕСТА ОДНОЙ КНОПКИ
 *
 * Пороги по-прежнему из Avis Button_1/2/3_Menu, но с двумя отличиями:
 *   - LONG и SHORT_LONG срабатывают ПО ТАЙМЕРУ (count >= BUTTON_PRESS_LONG),
 *     пока кнопка ещё зажата: по ним сразу запускается обратный отсчёт
 *     (выключение прибора, SOS). После срабатывания long_fired=1 - отпускание
 *     этой кнопки подавляется (ни SHORT, ни DOUBLE, ни pending);
 *   - SHORT выдаётся ОТЛОЖЕННО: сначала отпускание только запоминается
 *     (pending_short_ms), а сам SHORT формируется, когда окно DOUBLE истекло,
 *     а второй клик так и не пришёл. Иначе двойное нажатие давало бы лишнее
 *     одиночное действие (требование автора).
 *
 * Окно DOUBLE измеряется от НАЧАЛА второго нажатия (press_start = now - count;
 * на отпускании count заморожен и равен длительности), а не от момента опроса
 * отпускания - из-за 100-мс опроса Menu_Run() это иначе теряло бы настоящие
 * двойные клики с паузой 250-400 мс. MENU_POLL_MS компенсирует квантование.
 * DOUBLE = короткий+короткий; SHORT_LONG = короткий+длинный (в том же окне).
 *
 * Одному вызову соответствует не более одного жеста: ветки взаимоисключающие,
 * протухшие состояния гасятся в той же ветке, где обрабатываются.
 * КОНТЕКСТ: поток LVGL Task (Menu_Run каждый проход, 100 мс).                */
static void decode_button(uint8_t button, volatile Button_variables *pb)
{
  /* Параметр - НОМЕР кнопки 1..3 (как у Menu_Gesture), а массивы состояния
     декодера индексируются 0..2. */
  if ((button < 1u) || (button > 3u)) { return; }

  uint8_t idx = (uint8_t)(button - 1u);
  uint32_t now  = GetTick();
  uint8_t  gest = (uint8_t)GEST_NONE;

  if (pb->button_flag != 0u)
  {
    /* ---- кнопка зажата: начало нажатия + взвод двойного + LONG по таймеру */
    press_start_ms[idx] = press_start_of(now, pb->button_count);

    if (press_active[idx] == 0u)
    {
      press_active[idx] = 1u;
      long_fired[idx]   = 0u;          /* новый фронт нажатия - новый жест   */

      /* Alert_ButtonSoundMute() перенесена в menu_navigate() — перед блоком
         квитирования. Обе функции работают с жестом на одном уровне
         абстракции; mute срабатывает первым, ack снимает индикацию вторым. */
    }

    /* второй клик начался внутри окна DOUBLE? */
    if ((pending_short_ms[idx] != 0u) &&
        ((press_start_ms[idx] - pending_short_ms[idx]) <=
         (TIME_DOUBLE_CLICK + MENU_POLL_MS)))
    {
      double_armed[idx] = 1u;
    }

    if (pb->button_count >= BUTTON_PRESS_LONG)
    {
      /* длинное удержание фиксируем сразу, не дожидаясь отпускания */
      gest = (((pending_short_ms[idx] != 0u) || (double_armed[idx] != 0u))
              ? (uint8_t)GEST_SHORT_LONG : (uint8_t)GEST_LONG);
      pending_short_ms[idx] = 0u;      /* первый клик вошёл в SHORT_LONG     */
      double_armed[idx]     = 0u;
      long_fired[idx]       = 1u;      /* отпускание больше не даст жестов   */
      press_active[idx]     = 0u;
      /* гасим флаг и счёт: иначе LONG выстрелит снова на следующем проходе */
      pb->button_flag       = 0u;
      pb->button_count      = 0u;
    }
  }
  else
  {
    /* ---- кнопка отпущена (или флаг уже погашен длинным нажатием) */
    if (pb->button_count > BUTTON_PRESS_SHORT)
    {
      if (long_fired[idx] != 0u)
      {
        /* хвост LONG/SHORT_LONG: ничего не генерируем и pending не заряжаем */
        long_fired[idx]   = 0u;
        press_active[idx] = 0u;
      }
      else
      {
        press_start_ms[idx] = press_start_of(now, pb->button_count);

        if ((double_armed[idx] != 0u) ||
            ((pending_short_ms[idx] != 0u) &&
             ((press_start_ms[idx] - pending_short_ms[idx]) <=
              (TIME_DOUBLE_CLICK + MENU_POLL_MS))))
        {
          gest = (uint8_t)GEST_DOUBLE;
          pending_short_ms[idx] = 0u;
        }
        else
        {
          /* первый клик: SHORT пока НЕ выдаём - ждём окно DOUBLE */
          pending_short_ms[idx] = (now == 0u) ? 1u : now;
        }
        double_armed[idx] = 0u;
        press_active[idx] = 0u;
      }
      pb->button_count = 0u;
    }
    else if (pb->button_count > 0u)
    {
      /* короче антидребезга: дребезг, окно DOUBLE не трогаем, но взвод снимаем */
      pb->button_count  = 0u;
      double_armed[idx] = 0u;
      press_active[idx] = 0u;
      if (long_fired[idx] == 0u)
      {
        gest = (uint8_t)GEST_FAKE;
      }
      else
      {
        long_fired[idx] = 0u;
      }
    }
    else
    {
      if (long_fired[idx] != 0u)
      {
        /* отпускание после длинного жеста: гасим подавление */
        long_fired[idx]   = 0u;
        press_active[idx] = 0u;
        double_armed[idx] = 0u;
      }
      else if ((pending_short_ms[idx] != 0u) &&
               (double_armed[idx] == 0u) &&
               ((now - pending_short_ms[idx]) >= TIME_DOUBLE_CLICK))
      {
        /* окно истекло, второго клика нет - отложенный SHORT */
        gest = (uint8_t)GEST_SHORT;
        pending_short_ms[idx] = 0u;
      }
    }
  }

  if (gest != (uint8_t)GEST_NONE)
  {
    set_gesture(idx, gest);
    /* любой жест перезапускает таймер возврата на главный экран (Avis).
       FAKE - дребезг, авто-возврат он продлевать не должен.               */
    if (gest != (uint8_t)GEST_FAKE)
    {
      START_TIMER_RTC(TIMER_RTC_MAIN_RESET, VECTOR_MENU_AUTO_RETURN_S);
    }
  }
}

static void countdown_cancel(void);   /* отсчёт удержания (определение ниже) */

/* Сброс состояния кнопок и декодера. Одна ФИЗИЧЕСКАЯ кнопка PB1 несёт ДВЕ
   программные структуры: button1 (жесты навигации) и button_sos (SOS), поэтому
   гасим обе - иначе после включения/выключения или прерванного отсчёта
   останутся «призрачный» SHORT/DOUBLE (pending_short) и досчитанный SOS.
   button_pressed не трогаем: им владеет подсветка (Button_Run_Backlight).
   Звать из Menu_TurnOff(), Button_Run_Start(), Menu_Init() и при
   старте/отмене/завершении обратного отсчёта (выключение, SOS).
   КОНТЕКСТ: поток LVGL Task; Menu_Init - до потоков (только запись полей).    */
void Menu_ResetButtons(void)
{
  uint8_t i;

  for (i = 0u; i < 3u; i++)
  {
    press_start_ms[i]   = 0u;
    pending_short_ms[i] = 0u;
    press_active[i]     = 0u;
    double_armed[i]     = 0u;
    long_fired[i]       = 0u;
    menu_status.gestures[i] = (uint8_t)GEST_NONE;
  }

  /* Счётчики/флаги: декодер и Button_Run_Start работают по ним напрямую.
     Флаг гасим - жест, начатый до выключения/включения, не продолжается. */
  button1.button_count = 0u;
  button1.button_flag  = 0u;
  button2.button_count = 0u;
  button2.button_flag  = 0u;
  button3.button_count = 0u;
  button3.button_flag  = 0u;

  /* SOS - вторая структура на ту же PB1 (см. выше): гасим отдельно, чтобы
     удержание кнопки при включении не досчитало до порога 3 с.            */
  button_sos.button_count = 0u;
  button_sos.button_flag  = 0u;

  countdown_cancel();   /* прерванный отсчёт не переживает сброс кнопок */
}

/* ============================================================================
 *                     ВЫКЛЮЧЕНИЕ ПРИБОРА и SOS
 * ============================================================================ */

/* Выключение прибора - аналог TurnOffSystem() из Avis
   (docs/Menu_vector_Functionality.c.md): индикация гасится, статусы обмена/звука
   и общие ошибки сбрасываются, ставится бит «прибор выключен», в журнал уходит
   TYPE_TURN_OFF, модули обмена деинициализируются, sys_state.power =
   DEVICE_TURNED_OFF. Дальше Vector_Run_Indication() в состоянии OFF вызывает
   Button_Run_Start() - включение долгим нажатием Button3 (стандартный паттерн, где
   DisplayIndication при выключенном приборе крутит Button_Run_Start/TurnOffPower).
   Жест - LONG Button3 (1.5 с): он и есть подтверждение, поэтому отдельного
   обратного отсчёта нет. Включение и выключение - ОДНА кнопка Button3.
   ОТЛИЧИЯ от Avis (чего в проекте пока нет):
     - CountdownToShutdown()/TIMER_SHUTDOWN + LCD_CountdownToShutdown - обратный
       отсчёт на экране (автор: «потом сделаем»; задел - ROLLER_TURN_OFF и
       LCD_CountdownToShutdown() в TFT_indicator.c);
     - TurnOffPower() (SET_OFF(POWER_ON_*)): пина программной защёлки питания на
       этой плате нет (в .ioc не заведён, SET_ON(POWER_ON_MCU) в
       Button_Run_Start закомментирован), поэтому выключение ПРОГРАММНОЕ -
       экран гаснет (LCD_DeInit: подсветка 0 + RST), потоки видят
       DEVICE_TURNED_OFF;
     - очистки ошибок по каналам (Sensor[]/TurnOffPowerSensor): в SNS_CFG
       каналов нет (SNS_Dev_Type - задел), обнуляется Config_common.StateErr.
   КОНТЕКСТ: поток LVGL Task (menu_navigate).                                */
static void Menu_TurnOff(void)
{
  if (sys_state.power == DEVICE_TURNED_OFF){
    return;
  }
  Alert_Stop();   /* выключение - гасим любую индикацию */

#if (CONFIG_TYPE_LCD_TFT != 0)
  ui_reset_visibility_flags();      /* иконки/панели заголовка - в «скрыто» (Avis) */
#endif
  CLEAR_STATUS_COMMON_BIT(ST_COMMON_BIT_DATA_EXCHANGE);    /* Avis: выйти из режима обмена    */
  audio_sound_block_reset();                               /* Avis: снять блокировку звука    */
  Sns_Cfg_struct.Config_common.StateErr = 0;               /* Avis: очистка общих ошибок      */
  SET_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_OFF);           /* «прибор выключен» (логи не ведутся) */
#if CONFIG_SAVE_PARAM_LOG
  /* log_post() только СТАВИТ запись в RAM-очередь (во flash пишет Measure Task -
     Vector_RunFlashMemory, ~50 мс), поэтому из потока LVGL это безопасно.
     Если появится реальное снятие питания (пин POWER_ON_MCU), заменить на
     save_event_type_2(&Sns_Cfg_struct, TYPE_TURN_OFF) - он дренирует очередь
     синхронно до обесточивания.                                           */
  log_post(TYPE_TURN_OFF);
#endif
#if CONFIG_BLE
  Ble_DeInit(0);
#endif
#if CONFIG_LORA
  Lora_turnoff_system_set();
#endif
#if (CONFIG_TYPE_LCD_TFT != 0)
  /* Панель гасим ПОСЛЕ журнала и модулей: TFT_DeInit() = backlight_set(0) +
     LCD_RST_Clr() + TFT_Initialized = 0 (Menu_Draw после этого выходит по
     LCD_Get_flag_init() == 0 - LVGL не рисует в выключенную панель).     */
  LCD_DeInit();
#endif

  RESET_TIMER_RTC(TIMER_RTC_WARM);        /* прогрев следующего включения стартует с нуля */
  /* Гасим декодер и ОБЕ структуры PB1 (button1 + button_sos): отпускание
     Button3, которым выключили прибор, и удержание button1/button3 в момент
     выключения не должны дать «призрачный» SHORT/DOUBLE или досчитанный SOS
     после следующего включения. Счётчики кнопок при этом обнуляются - пока
     кнопку не отпустят, повторного LONG не будет (флаг тоже погашен).     */
  Menu_ResetButtons();

  sys_state.power = DEVICE_TURNED_OFF;
  /* Следующее включение снова начинается с заставки/прогрева: Menu_GoTo дёшево -
     LCD_DeInit уже выполнен, Menu_Draw() выйдет по флагу инициализации.   */
  Menu_GoTo((uint8_t)SCREEN_START);
}

/* ============================================================================
 *  ОБРАТНЫЙ ОТСЧЁТ УДЕРЖАНИЯ (выключение / SOS) - как CountdownToShutdown /
 *  CountdownToSOS Avis: таймер идёт, ПОКА кнопка зажата; цифра на экране
 *  меняется каждую секунду таймера; тик звука+вибро+света раз в секунду ведёт
 *  реестр Alert (ALERT_SHUTDOWN / ALERT_SOS_COUNTDOWN). Отпустил раньше -
 *  отмена (таймер + статус гаснут). Досчитал - действие.
 *  КОНТЕКСТ: поток LVGL Task (Menu_Run, 100 мс).                              */
static uint8_t s_cnt_kind = 0u;   /* 0 = нет, 1 = выключение, 2 = SOS, 3 = автовыключение (имитация) */
static uint8_t s_cnt_return = 0u; /* экран возврата после отсчёта */
static uint8_t s_cnt_final = 0u;  /* уже в финальной фазе (< 1000 мс) */

static void countdown_cancel(void)
{
  if ((s_cnt_kind == 1u) || (s_cnt_kind == 3u)) { RESET_TIMER(TIMER_SHUTDOWN); Alert_Clear(ALERT_SHUTDOWN);}
  else if (s_cnt_kind == 2u) { RESET_TIMER(TIMER_PRESS_SOS);  Alert_Clear(ALERT_SOS_COUNTDOWN);}
  s_cnt_kind = 0u;
  s_cnt_final = 0u;
}

static void countdown_start_shutdown(void)
{
  if ((sys_state.power == DEVICE_TURNED_OFF) || (s_cnt_kind != 0u)) { return; }
  s_cnt_return = menu_status.screen;
  s_cnt_kind = 1u;
  s_cnt_final = 0u;   /* начинаем с обычной фазы */
  START_TIMER(TIMER_SHUTDOWN, (uint16_t)VECTOR_COUNTDOWN_SHUTDOWN_MS);
  Alert_Set(ALERT_SHUTDOWN);
  Menu_GoTo((uint8_t)SCREEN_COUNTDOWN_SHUTDOWN);
}

/* Логика отсчёта (до навигации): отпустил - отмена; досчитал - действие. */
static void Menu_CountdownTick(void)
{
  if (s_cnt_kind == 0u) { return; }

  /* Вид 3 (автовыключение-имитация) НЕ проверяет удержание: held = 1 всегда. */
  uint8_t held = (s_cnt_kind == 3u) ? 1u : (s_cnt_kind == 1u)
      ? (uint8_t)((READ_PIN_IN(BUTTON_2) == VECTOR_KEY_PRESSED_LEVEL) ? 1u : 0u)
      : (uint8_t)((READ_PIN_IN(BUTTON_1) == VECTOR_KEY_PRESSED_LEVEL) ? 1u : 0u);
  if (held == 0u)
  {
    countdown_cancel();
    Menu_GoTo(s_cnt_return);
    return;
  }

  uint8_t expired = ((s_cnt_kind == 1u) || (s_cnt_kind == 3u)) ? (uint8_t)TEST_TIMER(TIMER_SHUTDOWN)
                                       : (uint8_t)TEST_TIMER(TIMER_PRESS_SOS);

  /* финальный сценарий запущен - ждём, пока он отработает
     (Alert_Busy() == 0), и только потом выполняем действие.                 */
  if (s_cnt_final != 0u)
  {
    if (Alert_Busy() != 0u) { return; }    /* сценарий ещё играет - ждём */
    if ((s_cnt_kind == 1u) || (s_cnt_kind == 3u))
    {
      RESET_TIMER(TIMER_SHUTDOWN);
      s_cnt_kind = 0u;
      s_cnt_final = 0u;
      Menu_TurnOff();
    }
    else
    {
      RESET_TIMER(TIMER_PRESS_SOS);
      s_cnt_kind = 0u;
      s_cnt_final = 0u;
      Sys_Cfg_Lock();
      SET_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_SOS);
      Sys_Cfg_Unlock();
#if CONFIG_LORA
      Lora_SetControlLoraBit(ST_LORA_BIT_SOS, 1u);
#endif
      Alert_Set(ALERT_SOS);
      Menu_ResetButtons();
      Menu_GoTo(s_cnt_return);
    }
    return;
  }

  if (expired == 0u) { return; }

  /* таймер истёк - гасим обычный статус и запускаем финальный
     сценарий (аналогично AlertSeq_PowerOn). Он отработает 600 мс и сам
     остановится; на следующем тике выполним действие.                        */
  if ((s_cnt_kind == 1u) || (s_cnt_kind == 3u))
  {
    Alert_Clear(ALERT_SHUTDOWN);
  }
  else
  {
    Alert_Clear(ALERT_SOS_COUNTDOWN);
  }
  Alert_Start(&AlertSeq_CountdownFinal);
  s_cnt_final = 1u;
}


/* SOS: удержание button_sos >= BUTTON_PRESS_SOS (3 с) запускает ОБРАТНЫЙ
   ОТСЧЁТ (TIMER_PRESS_SOS), а не мгновенное действие. Пока SOS уже поднят,
   повторное удержание не запускает отсчёт (сброс SOS - по LoRa downlink).   */
static void Button_Sos(void)
{
  if (button_sos.button_flag != 0u)
  {
    if ((s_cnt_kind == 0u) &&
        (button_sos.button_count >= BUTTON_PRESS_SOS) &&
        (TEST_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_SOS) == 0u))
    {
      s_cnt_return = menu_status.screen;
      s_cnt_kind = 2u;
      s_cnt_final = 0u;   /* начинаем с обычной фазы */
      START_TIMER(TIMER_PRESS_SOS, (uint16_t)VECTOR_COUNTDOWN_SOS_MS);
      Alert_Set(ALERT_SOS_COUNTDOWN);
      Menu_GoTo((uint8_t)SCREEN_COUNTDOWN_SOS);
    }
  }
  else
  {
    button_sos.button_count = 0u;   /* кнопка отпущена - счётчик с нуля */
  }
}

/* ============================================================================
 *                        НАВИГАЦИЯ ПО ЭКРАНАМ
 * Состав пунктов/статусов определит автор - пока каркас: на каждом экране
 * обрабатываются жесты, которых достаточно для обхода имеющихся экранов.
 * ============================================================================ */
static void menu_navigate(void)
{
	uint8_t g1 = Menu_Gesture(1u);
	uint8_t g2 = Menu_Gesture(2u);
	uint8_t g3 = Menu_Gesture(3u);

	/* ФИЗИЧЕСКОЕ РАСПОЛОЖЕНИЕ (указание автора): Button3 - ЛЕВАЯ кнопка,
	   Button2 - ПРАВАЯ. Ниже в ветках g2 - правая (вниз/вперёд, включение/
	   выключение), g3 - левая (вверх/назад): действия поменяны местами
	   относительно прежнего кода явно, без обмена значений. */

	/* Глушение звука ЛЮБОЙ кнопкой во время звукового оповещения.
	   Вызывается ДО квитирования: mute гасит звук мгновенно через gate
	   плеера, ack снимает индикацию в реестре на следующем тике арбитра.
	   Работает на ЛЮБОМ экране. Возврат игнорируем — жест не съедается,
	   уходит в навигацию или в квитирование ниже.                         */
	{
		uint8_t g_ack_mute = (((g1 != GEST_NONE) && (g1 != GEST_FAKE)) ||
				((g2 != GEST_NONE) && (g2 != GEST_FAKE))||
				((g3 != GEST_NONE) && (g3 != GEST_FAKE)));
		if(g_ack_mute == 1){
			(void)Alert_ButtonSoundMute();
		}
	}

	/* КВИТИРОВАНИЕ ЗЕЛЁНОЙ кнопкой (номер - ALERT_ACK_BUTTON, Alert_vector.h):
	   короткое нажатие гасит ИНДИКАЦИЮ приоритетного статуса (Alert_vector), а
	   сам СТАТУС и его таймеры остаются (требование автора п.2): неподвижность
	   продолжит отсчёт и отправит инцидент, если сотрудник не двигается.
	   Работает на ЛЮБОМ экране - до экранного switch.
	   Если квитировать нечего (активной индикации нет, либо она не снимается
	   вручную - «нет СИЗ/ГА/браслета»), жест НЕ съедаем: он уходит в навигацию
	   ниже. Кнопка выбирается по ALERT_ACK_BUTTON (1/2 -> Button1/2, иначе 3).
	   DOUBLE здесь тоже считается SHORT (menu_as_short, требование автора):
	   отдельного действия у квитирования нет.
	   КОНТЕКСТ: поток LVGL Task (Menu_Run, 100 мс).                          */
	{
		uint8_t *g_ack = (ALERT_ACK_BUTTON == 1u) ? &g1 :
				((ALERT_ACK_BUTTON == 2u) ? &g2 : &g3);
		if ((menu_as_short(*g_ack) == (uint8_t)GEST_SHORT) &&
				(Alert_AckButton() != (uint8_t)ALERT_NONE)){
			*g_ack = (uint8_t)GEST_NONE;
		}
	}

  /* Идёт обратный отсчёт (выключение/SOS) - навигацию не пускаем. */
  if (s_cnt_kind != 0u) { return; }


  /* Выключение прибора - ПОЭКРАННО (Menu_TurnOff): LONG Button2 на
     SCREEN_START уже работает, на SCREEN_MEASURE в Avis это LONG с обратным
     отсчётом (STATE_SCREEN_MEASURE_TO_COUNTDOWN -> CountdownToShutdown) -
     задел автора. Общий хук здесь убран: LONG Button2 на SCREEN_INFO_DEVICE и
     SCREEN_SETTING означает «назад», и глобальная ветка печатала бы
     «turn-off» одновременно с возвратом в меню.                         */
  /* ПРИОРИТЕТ ЖЕСТОВ ПОСТОЯННЫЙ (замечание автора п.3): на каждом
     экране цепочка else-if ВСЕГДА начинается с Button1 (вход/назад - важнее
     скролла), затем Button2 (вниз), затем Button3 (вверх); внутри кнопки
     LONG важнее SHORT. Так g1 не может «стать последним», как ранее.       */
  switch (menu_status.screen)
  {
    /* Заставка/прогрев (SCREEN_START): работают ТОЛЬКО выключение (LONG
       Button2 -> Menu_TurnOff) и SOS (удержание Button1 3 с - Button_Sos(),
       вызывается вне switch, в Menu_Run). Остальные жесты гасятся: листать во
       время прогрева нечего, а выход с экрана происходит сам - по истечении
       TIMER_RTC_WARM (Menu_Run) или по выключению. Авто-возврат
       TIMER_RTC_MAIN_RESET на этом экране отключён (Menu_Run): он короче
       прогрева (30 с против TIME_RTC_START 60 с) и увёл бы на SCREEN_MEASURE
       раньше времени.                                                   */
    case SCREEN_START:
      if (g2 == (uint8_t)GEST_LONG){
        countdown_start_shutdown();
      }
      break;
    /* Главный экран (Avis: STATE_SCREEN_MEASURE).
       LONG Button2 (правая) - выключение (Menu_TurnOff); на страницах сообщений
       (5/6) тот же LONG открывает соответствующее сообщение (голосовые/чат).
       В Avis выключение отсюда - LONG с обратным отсчётом
       (STATE_SCREEN_MEASURE_TO_COUNTDOWN -> CountdownToShutdown), у нас это
       задел автора: TIMER_SHUTDOWN + LCD_CountdownToShutdown, ROLLER_TURN_OFF.
       Вход в меню - Button2 SHORT_LONG (короткий клик + длинное удержание в
       окне DOUBLE), см. ТЗ п.3. DOUBLE без спецдействия = SHORT.            */
    case SCREEN_MEASURE:
    {
	    static const uint8_t item_screens[] = {
	    		SCREEN_MEASURE,
				SCREEN_MENU,
				SCREEN_VOICE_MESSAGE,
				SCREEN_TEXT_MESSAGE,
	    };

	    uint8_t item = 0;

	    if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
	    	menu_status.state_menu = meas_page_step(menu_status.state_menu, -1);
	    }
	    else if (g3 == (uint8_t)GEST_SHORT_LONG){
	    	/* короткий + длинный Button3 (левая) - страница ошибок (вне кольца) */
	    	menu_status.state_menu = MEAS_PAGE_ERR;
	    }
	    else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
	    	menu_status.state_menu = meas_page_step(menu_status.state_menu, +1);
	    }
	    else if (g2 == (uint8_t)GEST_LONG){
	    	if (menu_status.state_menu == MEAS_PAGE_VOICE){
	    		item = 2;
	    	}
	    	else if (menu_status.state_menu == MEAS_PAGE_CHAT){
	    		item = 3;
	    	}
	    	else {
	    		/* Выключение - обратный отсчёт удержания (CountdownToShutdown
	    		   Avis): отпустил раньше - отмена; досчитал - Menu_TurnOff.   */
	    		countdown_start_shutdown();
	    		break;
	    	}
	    }
	    else if (g2 == (uint8_t)GEST_SHORT_LONG){
	    	/* ВХОД В МЕНЮ (ТЗ п.3): state_menu сбросит Menu_GoTo - это
	    	   переход MEASURE -> MENU (номер страницы не наследуется).    */
	    	item = 1;
	    }

	    if (item >= (uint8_t)(sizeof(item_screens) / sizeof(item_screens[0]))){
	    	item = 0u;
	    }
	    Menu_GoTo(item_screens[item]);
	    break;
    }

    case SCREEN_MENU:
      /* Button1 SHORT - вход в пункт (приоритет Button1, стандартный паттерн
         Button_1_Menu): пункт списка -> экран. Пункт 3 «Журнал событий» -
         экран ещё не создан (автор), пока остаёмся на месте.            */
    	if (g2 == (uint8_t)GEST_LONG){
    		static const uint8_t item_screens[] = {
    				(uint8_t)SCREEN_INFO_DEVICE,     /* 0 - Информация (Panel0) */
					(uint8_t)SCREEN_SETTING,         /* 1 - Настройки  (Panel1) */
					(uint8_t)SCREEN_CONNECT_DEVICE,  /* 2 - Контроль оборудования (Panel2) */
//					(uint8_t)SCREEN_MENU,            /* 3 - Журнал событий (Panel3) */
    		};
    		uint8_t item = menu_status.state_menu;
    		if (item >= (uint8_t)(sizeof(item_screens) / sizeof(item_screens[0]))){
    			item = 0u;
    		}
    		Menu_GoTo(item_screens[item]);
#if (PASSWORD_ON == 1)
    		if(item == 1){
				if(setting_password_check(PASSWORD_SETTING_NUM) != PASSWORD_SETTING){// Настройка
					setting_password_enter(PASSWORD_SETTING_NUM);
				}
			}
#endif
    	}
    	else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
    		menu_status.state_menu = menu_step(menu_status.state_menu, 0u, MENU_ITEMS_COUNT, +1);
    	}
    	else if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
    		menu_status.state_menu = menu_step(menu_status.state_menu, 0u, MENU_ITEMS_COUNT, -1);
    	}
    	else if (g3 == (uint8_t)GEST_LONG){
    		Menu_GoTo((uint8_t)SCREEN_MEASURE);
    	}
    	break;

    /* Информация о приборе: Button2/3 SHORT - листать страницы
       (info_total_pages считает LCD_SubMenuInfo), Button3 (левая) LONG - назад
       в меню (жест-паттерн автора: LONG левой = «назад»).                 */
    case SCREEN_INFO_DEVICE:
    if (g3 == (uint8_t)GEST_LONG){
    	Menu_GoTo((uint8_t)SCREEN_MENU);
    }
    else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
    	menu_status.state_submenu = menu_step(menu_status.state_submenu, 0u, MENU_INFO_PAGES, +1);
    }
    else if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
    	menu_status.state_submenu = menu_step(menu_status.state_submenu, 0u, MENU_INFO_PAGES, -1);
    }
    break;

    /* Настройки: строки Panel1..3 (LCD_SubMenuSetting), Button3 (левая) LONG -
        назад. Button2 (правая) LONG - вход в выбранный пункт:
        0 - «Дата», 1 - «Время», 2 - «Язык». Для входа в любые пункты настроек
        требуется ввод пароля (SCREEN_SETTING_PASSWORD -> проверка -> SCREEN_SETTING). */
    case SCREEN_SETTING:
      if (g2 == (uint8_t)GEST_LONG){
        if (menu_status.state_submenu == 0u){
          setting_datetime_enter(0u, (uint8_t)SCREEN_SETTING_DATE);   /* «Дата»  */
        }
        else if (menu_status.state_submenu == 1u){
          setting_datetime_enter(8u, (uint8_t)SCREEN_SETTING_TIME);   /* «Время» */
        }
        else if (menu_status.state_submenu == 2u){
          setting_language_enter();                                   /* «Язык»  */
        }
      }
      else if (g3 == (uint8_t)GEST_LONG){
        Menu_GoTo((uint8_t)SCREEN_MENU);
      }
      else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
        menu_status.state_submenu = menu_step(menu_status.state_submenu, 0u, MENU_SETTING_ROWS, +1);
      }
      else if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
        menu_status.state_submenu = menu_step(menu_status.state_submenu, 0u, MENU_SETTING_ROWS, -1);
      }
      break;

    /* Настройка ДАТЫ (LCD_Data): разряды 0..7, 8 - «Отмена» (Back), 9 - Ok.
       Button1 SHORT - инкремент разряда либо нажатие Ok/Back; Button2/3
       SHORT - переход по разрядам (вниз/вверх); Button3 (левая) LONG - назад
       без сохранения. Сохранение (setting_datetime_save) ставит dirty_data ->
       SaveConfig при возврате на главный экран. */
    case SCREEN_SETTING_DATE:
      if (menu_as_short(g1) == (uint8_t)GEST_SHORT){
        if (s_dt_rank == 9u){
          setting_datetime_save();
          Menu_GoTo((uint8_t)SCREEN_SETTING);
        }
        else if (s_dt_rank == 8u){
          Menu_GoTo((uint8_t)SCREEN_SETTING);
        }
        else {
          dt_inc(&s_dt_tm, s_dt_rank);
        }
      }
      else if (g3 == (uint8_t)GEST_LONG){
        Menu_GoTo((uint8_t)SCREEN_SETTING);
      }
      else if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
        s_dt_rank = menu_step(s_dt_rank, 0u, 10u, +1);
      }
      else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
        s_dt_rank = menu_step(s_dt_rank, 0u, 10u, -1);
      }
      break;

    /* Настройка ВРЕМЕНИ (LCD_Time): разряды 8..11, 12 - «Отмена» (Back),
       13 - Ok. Управление - как у даты. */
    case SCREEN_SETTING_TIME:
      if (menu_as_short(g1) == (uint8_t)GEST_SHORT){
        if (s_dt_rank == 13u){
          setting_datetime_save();
          Menu_GoTo((uint8_t)SCREEN_SETTING);
        }
        else if (s_dt_rank == 12u){
          Menu_GoTo((uint8_t)SCREEN_SETTING);
        }
        else {
          dt_inc(&s_dt_tm, s_dt_rank);
        }
      }
      else if (g3 == (uint8_t)GEST_LONG){
        Menu_GoTo((uint8_t)SCREEN_SETTING);
      }
      else if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
        s_dt_rank = menu_step(s_dt_rank, 8u, 6u, +1);
      }
      else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
        s_dt_rank = menu_step(s_dt_rank, 8u, 6u, -1);
      }
      break;

    /* Выбор ЯЗЫКА (LCD_Language): позиции 0 - значение языка, 1 - «Сохранить»
       (Ok), 2 - «Отмена» (Back). Button1 SHORT - переключить язык на позиции 0
       либо нажать Ok/Back; Button2/3 SHORT - переход по позициям (вниз/вверх);
       Button3 (левая) LONG - назад без сохранения. Подтверждение
       (setting_language_save) пишет язык в конфиг и ставит dirty_data. */
    case SCREEN_SETTING_LANGUAGE:
      if (menu_as_short(g1) == (uint8_t)GEST_SHORT){
        if (s_lang_rank == 1u){
          setting_language_save();
          Menu_GoTo((uint8_t)SCREEN_SETTING);
        }
        else if (s_lang_rank == 2u){
          Menu_GoTo((uint8_t)SCREEN_SETTING);
        }
        else {
          /* Пока меняется только отображаемое название языка. */
          s_lang_sel = (uint8_t)((s_lang_sel == (uint8_t)RUS) ? (uint8_t)EN : (uint8_t)RUS);
        }
      }
      else if (g3 == (uint8_t)GEST_LONG){
        Menu_GoTo((uint8_t)SCREEN_SETTING);
      }
      else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
    	  s_lang_rank = menu_step(s_lang_rank, 0u, 3u, +1);
      }
      else if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
    	  s_lang_rank = menu_step(s_lang_rank, 0u, 3u, -1);
      }
      break;

    /* Ввод пароля (SCREEN_SETTING_PASSWORD): разряды 0..2 (мигают),
        3 - «Подтвердить» (Ok), 4 - «Отмена» (Back).
        Button1 SHORT - инкремент разряда либо нажать Ok/Back;
        Button2/3 SHORT - переход по позициям (вниз/вверх);
        Button3 (левая) LONG - назад в меню без ввода. */
#if (PASSWORD_ON == 1)
    case SCREEN_SETTING_PASSWORD:
      if (menu_as_short(g1) == (uint8_t)GEST_SHORT){
    	  if (s_pwd_rank == 3u){
    		  Menu_GoTo((uint8_t)SCREEN_MENU);
    		  if(menu_status.state_menu == 1){	// Настройка
				  if (setting_password_check(PASSWORD_SETTING_NUM) == PASSWORD_SETTING){
					  Menu_GoTo((uint8_t)SCREEN_SETTING);
				  }
    		  }
    	  }
    	  else if (s_pwd_rank == 4u){
    		  Menu_GoTo((uint8_t)SCREEN_MENU);
    	  }
    	  else if(s_pwd_rank < 3){
    		  setting_password_inc();
    	  }
      }
      else if (g3 == (uint8_t)GEST_LONG){
    	  Menu_GoTo((uint8_t)SCREEN_MENU);
      }
      else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
    	  s_pwd_rank = menu_step(s_pwd_rank, 0u, 5u, +1);
      }
      else if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
    	  s_pwd_rank = menu_step(s_pwd_rank, 0u, 5u, -1);
      }
      break;
#endif
    /* Контроль оборудования: 4 пункта (Газоанализатор/СИЗ/Браслет/Маяки),
       но Panel0 занята заголовком, поэтому на экране 3 строки (Panel1..3).
       Курсор 0..3; отображение (окно/последний пункт в первой строке) решает
       LCD_SubMenuConnect (TFT_indicator.c). Button3 (левая) LONG - назад в меню. */
    case SCREEN_CONNECT_DEVICE:
      /* Button2 (правая) LONG - вход в список выбранного типа (как вход в
         пункт главного меню): курсор типа запоминаем в connect_dev, Menu_GoTo
         сбросит state_submenu в 0 - это начальный курсор списка устройств. */
      if (g2 == (uint8_t)GEST_LONG){
        menu_status.connect_dev = menu_status.state_submenu;
        Menu_GoTo((uint8_t)SCREEN_CONNECT_DEVICE_LIST);
      }
      else if (g3 == (uint8_t)GEST_LONG){
        Menu_GoTo((uint8_t)SCREEN_MENU);
      }
      else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
        menu_status.state_submenu = menu_step(menu_status.state_submenu, 0u, MENU_CONNECT_ROWS, +1);
      }
      else if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
        menu_status.state_submenu = menu_step(menu_status.state_submenu, 0u, MENU_CONNECT_ROWS, -1);
      }
      break;

    /* Список устройств выбранного типа (LCD_SubMenuDeviceList): число строк -
       lcd_sys.total_device_rows (публикует отрисовка, аналог total_info_pages).
       Button2/3 SHORT - листать строки, Button3 (левая) LONG - назад к списку
       типов (курсор типа восстанавливаем: Menu_GoTo сбрасывает state_submenu).
       Button2 (правая) LONG - окно подтверждения MAC выбранной строки. */
    case SCREEN_CONNECT_DEVICE_LIST:
      /* Окно MAC - только для СИЗ и браслета (у ГА и маяков MAC задан
         прошивкой): для остальных g2 LONG игнорируется. */
      if ((g2 == (uint8_t)GEST_LONG) &&
          (CONNECT_DEV_MAC_EDIT(menu_status.connect_dev) != 0u)){
        uint8_t mac[6] = {0};
        LCD_MacScan(mac);
        if (mac_is_valid(mac) != 0u){
          /* Строку запоминаем: Menu_GoTo сбросит state_submenu в 0 - на экране
             окна это выбор кнопки «Новый» (0). */
          menu_status.connect_row = menu_status.state_submenu;
          Menu_GoTo((uint8_t)SCREEN_CONNECT_DEVICE_MAC);
        }
        /* MAC не считан (нули) или 0xFF - окно не открываем. */
      }
      else if (g3 == (uint8_t)GEST_LONG){
        Menu_GoTo((uint8_t)SCREEN_CONNECT_DEVICE);
        menu_status.state_submenu = menu_status.connect_dev;
      }
      else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
        menu_status.state_submenu = menu_step(menu_status.state_submenu, 0u, MENU_DEVICE_ROWS, +1);
      }
      else if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
        menu_status.state_submenu = menu_step(menu_status.state_submenu, 0u, MENU_DEVICE_ROWS, -1);
      }
      break;

    /* Окно подтверждения MAC (SCREEN_CONNECT_DEVICE_MAC): Button2/3 SHORT -
       переключить кнопку «Новый»/«Назад», Button1 SHORT - нажать выбранную.
       «Новый» сохраняет считанный MAC в таблицу (LCD_MacStore, заглушка) и
       возвращает в список; «Назад» - возврат без сохранения. */
    case SCREEN_CONNECT_DEVICE_MAC:
      /* Подтверждение/выход по Button1 SHORT - только для СИЗ и браслета; для
         ГА и маяков действие невозможно (окно для них и не открывается). */
      if (menu_as_short(g1) == (uint8_t)GEST_SHORT){
        if (menu_status.state_submenu == 0u){
          uint8_t mac[6] = {0};
          LCD_MacScan(mac);
          /* Невалидный (целиком нули/0xFF) MAC не сохраняем. */
          if (mac_is_valid(mac) != 0u){
            LCD_MacStore(menu_status.connect_dev, menu_status.connect_row, mac);
            menu_status.dirty_data = 1u;
          }
        }
        Menu_GoTo((uint8_t)SCREEN_CONNECT_DEVICE_LIST);
        menu_status.state_submenu = menu_status.connect_row;
      }
      else if ((menu_as_short(g2) == (uint8_t)GEST_SHORT) ||
               (menu_as_short(g3) == (uint8_t)GEST_SHORT)){
        menu_status.state_submenu = (menu_status.state_submenu == 0u) ? 1u : 0u;
      }
      break;

    /* Список текстовых сообщений сервера (чат, LCD_SubMenuChat): Button2/3
       SHORT - листать страницы (lcd_sys.total_chat_pages), Button3 (левая)
       LONG - назад на экран измерений. Статус ALERT_MESSAGE уже снят входом
       (Menu_GoTo -> Alert_MessageMarkRead). */
    case SCREEN_TEXT_MESSAGE:
      if (g3 == (uint8_t)GEST_LONG){
        Menu_GoTo((uint8_t)SCREEN_MEASURE);
      }
      else if (menu_as_short(g2) == (uint8_t)GEST_SHORT){
        menu_status.state_submenu = menu_step(menu_status.state_submenu, 0u, MENU_CHAT_PAGES, +1);
      }
      else if (menu_as_short(g3) == (uint8_t)GEST_SHORT){
        menu_status.state_submenu = menu_step(menu_status.state_submenu, 0u, MENU_CHAT_PAGES, -1);
      }
      break;

    /* Голосовые сообщения - задел автора (экран-заглушка). Назад - LONG левой. */
    case SCREEN_VOICE_MESSAGE:
      if (g3 == (uint8_t)GEST_LONG){
        Menu_GoTo((uint8_t)SCREEN_MEASURE);
      }
      break;

    default:
      Menu_GoTo((uint8_t)SCREEN_MEASURE);
      break;
  }

  /* Непрошенные жесты гасим (иначе зависнут в слоте и выстрелят позже). */
  (void)g1; (void)g2; (void)g3;
}

/* ============================================================================
 *                            ВНЕШНИЕ ТОЧКИ
 * ============================================================================ */

/* Инициализация меню. КОНТЕКСТ: Measure Task (из Vector_Run_Pre_Init).     */
void Menu_Init(void)
{
  menu_status.screen          = (uint8_t)SCREEN_START;
  menu_status.screen_prev     = (uint8_t)SCREEN_START;
  TO_GO_STATE_SCREEN((uint8_t)SCREEN_START);   /* зеркало для LCD_Fill_Template */
  menu_status.state_menu      = 0u;
  menu_status.state_submenu   = 0u;
  menu_status.connect_dev     = 0u;
  menu_status.connect_row     = 0u;
  s_dt_rank                   = 0u;
  memset(&s_dt_tm, 0, sizeof(s_dt_tm));
  s_lang_sel                  = 0u;
  s_lang_rank                 = 0u;
#if (PASSWORD_ON == 1)
  s_pwd_set[0]                = 0u;
  s_pwd_set[1]                = 0u;
  s_pwd_rank                  = 0u;
  s_pwd_num                   = 0u;
#endif
  menu_status.dirty_data      = 0u;
  menu_status.last_gesture_ms = 0u;
  menu_status.screen_since_ms = VTICK_MS();
  /* Слоты жестов и состояние декодера - в ноль: при старте кнопки могли
     остаться зажатыми (в т.ч. PB1 с зеркалом button_sos), а протухший жест
     выстрелил бы на первом же проходе Menu_Run().                        */
  Menu_ResetButtons();

  /* Авто-возврат на главный экран: стандартный паттерн (TIMER_RTC_MAIN_RESET). */
  START_TIMER_RTC(TIMER_RTC_MAIN_RESET, VECTOR_MENU_AUTO_RETURN_S);

  /* Прогрев (SCREEN_START): таймер взведёт Button_Run_Start() при включении
     прибора (TIME_RTC_START). Здесь - сброс, чтобы флаг случайным образом не
     остался от прошлого включения и заставка не пролистнулась мгновенно.  */
  RESET_TIMER_RTC(TIMER_RTC_WARM);

  /* Мигание зарядки/ошибок на экране (Avis: TIMER_RTC_DISP_FLASHING_SYSTEM). */
  state_flashing_system = 0u;
  START_TIMER_RTC(TIMER_RTC_DISP_FLASHING_CHARGE, TIME_RTC_DISP_FLASHING_CHARGE);
}

/* Цикл меню (вызывается из Vector_Run_Indication(), поток LVGL Task,
   по timer.flag_100ms - 100 мс): жесты -> навигация -> авто-возврат ->
   dirty_data -> отрисовка. НЕ блокируется.                                 */
/* АВТОВЫКЛЮЧЕНИЕ по критическому заряду (порт Avis Critical_Battery_System):
   в рабочем режиме (DEVICE_TURNED_ON) при живом бите CRITICAL_BATTERY
   запускается окно TIMER_RTC_TURN_ON_BAT; по его истечении - обратный отсчёт
   выключения (TIMER_SHUTDOWN) и экран SCREEN_COUNTDOWN_IMIT (имитация, БЕЗ
   отмены кнопкой; s_cnt_kind = 3). Биты ставит Battery_System (main_vector.c,
   Measure Task) - он работает и при выключенном приборе.
   КОНТЕКСТ: поток LVGL Task (вызов из Menu_Run).                             */
void Critical_Battery_System(void)
{
  if (sys_state.power == DEVICE_TURNED_OFF_PRE_INIT)
  {
    return;   /* до конца Pre_Init не работаем */
  }

  if ((TEST_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_CRITICAL_BATTERY) != 0u) &&
      (sys_state.power == DEVICE_TURNED_ON))
  {
    if (TEST_TIMER_RTC(TIMER_RTC_TURN_ON_BAT))
    {
      RESET_TIMER_RTC(TIMER_RTC_TURN_ON_BAT);
      RESET_TIMER_RTC(TIMER_RTC_LOW_BAT);
      s_cnt_return = (uint8_t)SCREEN_MEASURE;
      s_cnt_kind   = 3u;               /* ведёт Menu_CountdownTick (имитация) */
      s_cnt_final  = 0u;
      START_TIMER(TIMER_SHUTDOWN, (uint16_t)VECTOR_COUNTDOWN_SHUTDOWN_MS);
      Alert_Set(ALERT_SHUTDOWN);
      if (sys_state.power != DEVICE_TURNED_OFF)
      {
        Menu_GoTo((uint8_t)SCREEN_COUNTDOWN_IMIT);
      }
    }
    else if ((s_cnt_kind == 0u) &&
             (TEST_TIMER_RUN_RTC(TIMER_RTC_TURN_ON_BAT) == 0u) &&
             (TEST_TIMER_RTC(TIMER_RTC_TURN_ON_BAT) == 0u))
    {
      START_TIMER_RTC(TIMER_RTC_TURN_ON_BAT, TIME_RTC_TURN_ON_BAT);
    }
  }
  else
  {
    RESET_TIMER_RTC(TIMER_RTC_TURN_ON_BAT);
  }
}

void Menu_Run(void)
{
  decode_button(1u, &button1);
  decode_button(2u, &button2);
  decode_button(3u, &button3);

  /* SOS - свой счётчик (button_sos), работает на любом экране: до декодера
     жестов, чтобы удержание Button1 3 с не «съедалось» экранной навигацией. */
  Button_Sos();
  Menu_CountdownTick();

  /* Автовыключение по критическому заряду (Avis Critical_Battery_System). */
  Critical_Battery_System();

  menu_navigate();

  /* Заставка/прогрев: TIMER_RTC_WARM взведён при включении прибора
     (Button_Run_Start, TIME_RTC_START = 60 с). По истечении прибор переходит в
     рабочий режим - sys_state.power = DEVICE_TURNED_ON и экран измерений (Avis:
     Screen_status_flip case 7 - TO_GO_STATE_SCREEN(STATE_SCREEN_MEASURE) +
     sys_state.power = DEVICE_TURNED_ON). Всё время прогрева sys_state.power =
     DEVICE_TURNED_ON_1 («включён без звука/вибро - используется для прогрева и
     авто-выключения», shared_types.h): Menu_Run() при этом вызывается, но
     оповещения не запускаются.                                            */
  if ((menu_status.screen == (uint8_t)SCREEN_START) && (TEST_TIMER_RTC(TIMER_RTC_WARM) != 0)){
    RESET_TIMER_RTC(TIMER_RTC_WARM);
    sys_state.power = DEVICE_TURNED_ON;
    Menu_GoTo((uint8_t)SCREEN_MEASURE);
  }

  /* Авто-возврат на главный экран по истечении TIMER_RTC_MAIN_RESET.
     На SCREEN_START не действует (прогрев длиннее VECTOR_MENU_AUTO_RETURN_S). */
  if (TEST_TIMER_RTC(TIMER_RTC_MAIN_RESET) != 0){
    RESET_TIMER_RTC(TIMER_RTC_MAIN_RESET);
    if ((menu_status.screen != (uint8_t)SCREEN_MEASURE) &&
        (menu_status.screen != (uint8_t)SCREEN_START)){
      Menu_GoTo((uint8_t)SCREEN_MEASURE);
    }
  }

  /* Avis Button_Menu(): при возврате на главный экран - сохранить конфиг,
     если в меню что-то меняли.                                              */
  if ((menu_status.screen == (uint8_t)SCREEN_MEASURE) && (menu_status.dirty_data != 0u)){
    menu_status.dirty_data = 0u;
    cmd_state.save_config = 1u;
  }
  Button_Run_Backlight();
  Menu_Draw();
}


//===========================================================================================================================
// Для регуляции подстветки, запуск таймера
void Button_Run_Backlight(void)
{
#if (CONFIG_TYPE_LCD_TFT == 0)
	  if(TEST_TIMER_RTC(TIMER_RTC_LIGHT_RESET)){
		RESET_TIMER_RTC(TIMER_RTC_LIGHT_RESET);
		button1.button_pressed = 0;
	  }
#else
//    backlight_set(Sns_Cfg_struct.Config_common.Reserve[0]);
    if((button1.button_pressed) || (button2.button_pressed) || (button3.button_pressed)){
    	button1.button_pressed = 0;
    	button2.button_pressed = 0;
    	button3.button_pressed = 0;
    	backlight_set(40);
    	START_TIMER_RTC(TIMER_RTC_LIGHT_RESET, TIME_RTC_LIGHT_RESET*12);
    }
    if(TEST_TIMER_RTC(TIMER_RTC_LIGHT_RESET)){
    	RESET_TIMER_RTC(TIMER_RTC_LIGHT_RESET);
    	backlight_set(5);
    }
#endif
}
//===========================================================================================================================
//Обработка нажатия кнопки, при включение
//#define VIBRO_OFF() tmr_channel_enable(TMR4, TMR_SELECT_CHANNEL_1, FALSE);
//#define VIBRO_ON()  tmr_channel_enable(TMR4, TMR_SELECT_CHANNEL_1, TRUE);
//#define VIBRO_ST()	(TMR4->cctrl_bit.c1en)
void Button_Run_Start(void)
{
	Button_Run_Backlight();
	/* Включение - удержание Button2 (вторая/правая кнопка), как и выключение. */
	if(button2.button_count >= BUTTON_PRESS_LONG){
		/* БЛОКИРОВКА ВКЛЮЧЕНИЯ при критическом заряде (Avis Button_Run_Start):
		   прибор НЕ включаем; взводим TIMER_RTC_OFF_BAT_CRITICAL_LOW (показ
		   заряда в DisplayChargeIndicationTurnOff), обнуляем счётчик и выходим.
		   Заряд - live-значение Battery_System (Measure Task, читается и в OFF). */
		if (TEST_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_CRITICAL_BATTERY)){
			START_TIMER_RTC(TIMER_RTC_OFF_BAT_CRITICAL_LOW, TIME_RTC_OFF_BAT_CRITICAL_LOW);
			button2.button_count = 0;
			return;
		}
		//------------------------------------------------------------------------
//		SET_ON(POWER_ON_MCU);
#if CONFIG_DISPLAY
		/* Основа меню: машина экранов + декодер жестов кнопок. Экраны/статусы
		 * 			 определит автор - каркас уже считает кнопки и ходит по screen_t.        */
		Menu_Init();
#endif
		//------------------------------------------------------------------------
		// Инициализация ЭКРАНА (панели) - при включении по кнопке. LVGL и UI
		// SquareLine к этому моменту уже созданы: ui_lv_init() вызывается ДО
		// потоков в конце Vector_Run_Pre_Init() (порядок из Avis, указание
		// автора: «сначала инициализация ui, потом потоки и инициализация
		// экрана во время включения по кнопке»). Это обязательно: TFT_Init()
		// внутри зовёт TFT_Rotation(), а там lv_obj_invalidate(lv_scr_act()) -
		// без созданного дисплея lv_scr_act() == NULL, и lv_obj_invalidate(NULL)
		// давал hard fault. TFT_Init само-guard'ится флагом TFT_Initialized,
		// повторно ui_lv_init() здесь звать НЕЛЬЗЯ (пересоздаст объекты).
		// КОНТЕКСТ: поток LVGL Task - тот же поток позже крутит lv_timer_handler
		// (LVGL однопоточен).
#if (CONFIG_TYPE_LCD_TFT != 0)
		if (LCD_Get_flag_init() == 0u){
			LCD_Init();
#if VECTOR_LCD_USE_LVGL
			/* RAM панели после включения (и после программного выключения
			   Menu_TurnOff -> LCD_DeInit) содержит мусор, а объекты LVGL живут
			   в RAM и не пересоздаются: помечаем активный экран и верхний слой
			   (там PanelHead/ImageMirax) грязными - ближайший lv_timer_handler()
			   (гейт TFT_Initialized == 1 в lvgl_task_function, main_vector.c) перерисует кадр
			   целиком.                                                      */
			lv_obj_invalidate(lv_screen_active());
			lv_obj_invalidate(lv_layer_top());
#endif
		}
#endif
		//------------------------------------------------------------------------
#if CONFIG_LORA
		Lora_DeInit(0);
#endif
#if CONFIG_LORA_G
    	Lora_g_DeInit(0);
#endif
#if CONFIG_GPS
    	Gps_DeInit(0);
#endif
		//------------------------------------------------------------------------
		/* Датчики на I2C1: BME280 / LIS3DH / MAX17048 (включаются CONFIG_*).
		   Результат - в sensors_status.*_ok и в логе.                            */
		/* MAX17048: quickStart + лимиты напряжения от BAT_MIN/BAT_MAX конфига
		   (автор) - до sensors_init(), конфиг к этому моменту прочитан.     */
		Battery_Init();

		sensors_init();
		//------------------------------------------------------------------------
		/* Инициализация NFC-трансивера CLRC66301 при включении прибора.
		 * nfs_vector_init() допустим и до планировщика (ожидание числом
		 * проходов цикла). КОНТЕКСТ: поток LVGL Task.                  */
#if VECTOR_NFS
		nfs_vector_init();
#endif
		//------------------------------------------------------------------------
		// Индикация (замечание автора): НЕБЛОКИРУЮЩЕ - через движок индикации
		// Alert_vector: 3 писка ИЗ ПАМЯТИ МК (audio_beep - клип 240 мс во
		// внутренней flash, не зависит от внешней SPI-flash), пауза 300 мс.
		// Delay() здесь нельзя: фазы ведёт Alert_IndicationTick() (~10 мс) из потока
		// LVGL Task. Будущие тревоги - так же: const-таблица фаз "свет ->
		// звук -> вибро" в любом порядке (примеры в комментариях Alert_vector.c),
		// голосовое сообщение - одна фаза ALERT_CH_SOUND с SND_* из образа.
		Alert_Start(&AlertSeq_PowerOn);
	    //------------------------------------------------------------------------
		/* Включение - это удержание Button3 до LONG, а на той же PB1 висит
		   button_sos: Menu_ResetButtons() гасит ОБЕ структуры и состояние
		   декодера, иначе отпускание/повторное нажатие дали бы «призрачный»
		   SHORT и досчитанный SOS сразу после включения. Счётчик button3 при
		   этом обнулён - пока кнопку не отпустят, повторного LONG не будет. */

	    /* Прибор включён БЕЗ звука/вибро - состояние прогрева (shared_types.h:
	       DEVICE_TURNED_ON_1 «используется для прогрева и авт выкл.»). Экран -
	       SCREEN_START (заставка), рабочий режим включит Menu_Run() по
	       истечении TIMER_RTC_WARM.                                        */
	    sys_state.power = DEVICE_TURNED_ON_1;
	    START_TIMER_RTC(TIMER_RTC_WARM, TIME_RTC_START);
	    //вход в обычный режим работы!!!!!!!!!!!
	    START_TIMER_RTC(TIMER_RTC_LIGHT_RESET, TIME_RTC_LIGHT_RESET*12);
	    CLEAR_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_OFF)
	    //------------------------------------------------------------------------
#if CONFIG_SAVE_PARAM_LOG
	    log_post(TYPE_TURN_ON);
#endif
	}
	else if(button2.button_flag == 0){
		button2.button_count = 0;
	}
}

/* Аналог Avis_Run_Indication (Avis_main.c) - вызывается из потока LVGL Task
   (main_vector.c) по timer.flag_100ms. КОНТЕКСТ: поток LVGL Task.
   sys_state.power: ON/ON_1 -> Menu_Run() (кнопки/меню/отрисовка); OFF и
   OFF_PRE_INIT -> ничего (в Avis при OFF здесь DisplayChargeIndicationTurnOff
   + Button_Run_Start - экран заряда при выключенном приборе, появится с
   продуктовой кнопкой включения, PLAN этап 6). PRE_INIT сюда не попадает:
   LVGL Task (когда будет создан) ждёт завершения Vector_Run_Pre_Init
   (sys_state.power/cnt_pre_init) - как receiver в main_vector.c (PLAN п.60).     */
/* Avis DisplayChargeIndicationTurnOff: экран заряда в ВЫКЛЮЧЕННОМ состоянии.
   Ветки (как у Avis):
     - CRITICAL_BATTERY && идёт TIMER_RTC_OFF_BAT_CRITICAL_LOW (взведён
       Button_Run_Start при попытке включения): держим панель и рисуем экран
       заставки с зарядом (мигает раз в секунду);
     - BAT_CHARGE: идёт зарядка - то же;
     - иначе: сброс таймера, гасим панель.
   Порт Avis: пины питания (TurnOnPower/TurnOffPower) в Vector не заведены -
   выключение ПРОГРАММНОЕ (LCD_DeInit); отдельные DisplayTimeCurrent/
   DisplayChargeIndication не нужны - всю отрисовку делает Menu_Draw()
   (LCD_Fill_Template + LCD_Battery). КОНТЕКСТ: поток LVGL Task
   (Vector_Run_Indication, sys_state.power == DEVICE_TURNED_OFF).            */
void DisplayChargeIndicationTurnOff(void)
{
#if (CONFIG_TYPE_LCD_TFT != 0)
  /* Фаза мигания заряда (инверсия раз в секунду). */
  if (TEST_TIMER_RTC(TIMER_RTC_DISP_FLASHING_CHARGE))
  {
    RESET_TIMER_RTC(TIMER_RTC_DISP_FLASHING_CHARGE);
    START_TIMER_RTC(TIMER_RTC_DISP_FLASHING_CHARGE, TIME_RTC_DISP_FLASHING_CHARGE);
    state_flashing_system = (uint8_t)!state_flashing_system;
  }

  if (TEST_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_CRITICAL_BATTERY) &&
      TEST_TIMER_RUN_RTC(TIMER_RTC_OFF_BAT_CRITICAL_LOW))
  {
    /* Критический заряд: держим панель и показываем экран заряда
       (состояние SCREEN_CHARGE_CRITICAL - рисует Menu_Draw). */
    if (LCD_Get_flag_init() == 0u) { LCD_Init(); }
    Menu_GoTo((uint8_t)SCREEN_CHARGE_CRITICAL);
    Menu_Draw();
  }
  else if (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_BAT_CHARGE))
  {
    /* Идёт зарядка: то же (писк/вибро начала зарядки - задел, Avis 200 мс);
       состояние SCREEN_CHARGE_ON - рисует Menu_Draw. */
    if (LCD_Get_flag_init() == 0u) { LCD_Init(); }
    RESET_TIMER(TIMER_CHARGE_SOUND_VIBRO);
    Menu_GoTo((uint8_t)SCREEN_CHARGE_ON);
    Menu_Draw();
  }
  else
  {
    if (TEST_TIMER_RTC(TIMER_RTC_OFF_BAT_CRITICAL_LOW))
    {
      RESET_TIMER_RTC(TIMER_RTC_OFF_BAT_CRITICAL_LOW);
    }
    if (LCD_Get_flag_init() != 0u) { LCD_DeInit(); }
    /* Вернуть заставку, чтобы следующий показ заряда/включение начинались
       с корректного перехода (Menu_GoTo дёшев: панель уже погашена). */
    Menu_GoTo((uint8_t)SCREEN_START);
  }
#endif
}

void Vector_Run_Indication(void)
{
  switch (sys_state.power)
  {
    case DEVICE_TURNED_ON:
    case DEVICE_TURNED_ON_1:      /* включён без звука/вибро (прогрев) */
      Menu_Run();
      break;
    case DEVICE_TURNED_OFF:
      DisplayChargeIndicationTurnOff();
      /* индикация заряда при выключенном приборе DisplayChargeIndicationTurnOff и обработка кнопки включения.   */
    	Button_Run_Start();
      break;
    case DEVICE_TURNED_OFF_PRE_INIT:
      /* старт: потоки ещё не допущены в рабочий режим - сюда
         вызов в норме не попадает, ветка - страховка.                     */
      break;
    default:
      break;
  }
}

#endif /* CONFIG_DISPLAY */

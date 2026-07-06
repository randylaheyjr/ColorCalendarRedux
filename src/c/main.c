#include <pebble.h>

#define DAYS_PER_WEEK 7
#define TM_BEGIN_YEAR 1900
#define TITLE_MAX_LEN 15
#define SUNDAY_INDEX 0
#define SATURDAY_INDEX 6
#define MAX_DAY_LEN 3
#define MAX_ROW_INDEX 5
#define IS_EURO_KEY 0

#define HEADER_CORNER_RADIUS 5

// Touch gesture thresholds (in pixels). Kept small enough to feel responsive
// on the 168px-tall basalt display and large enough to avoid false swipes on
// the 260px-tall gabbro display.
#define SWIPE_MIN_PX 30
#define TAP_MAX_PX 12

static const char * MONTH_NAMES[] = {
  "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};

static const char * WEEK_LABELS[] = {
  "S", "M", "T", "W", "T", "F", "S"
};

static Window * main_window;
static Layer * main_layer;
static PropertyAnimation * property_animation;

static struct tm current_time;
static struct tm current_begin_month;
static struct tm next_begin_month;
static int next_direction = 0;
static int current_offset = 0;
static struct tm day_to_draw;

static uint8_t header_color = GColorLightGrayARGB8;
static uint8_t title_color = GColorRedARGB8;
static uint8_t sat_sun_color = GColorDarkGrayARGB8;
static uint8_t week_day_color = GColorBlackARGB8;
static uint8_t day_color = GColorBlackARGB8;
static uint8_t current_day_color = GColorVeryLightBlueARGB8;
static uint8_t current_day_text_color = GColorWhiteARGB8;
static uint8_t other_month_day_color = GColorLightGrayARGB8;

static uint8_t is_euro = 0;

// ---------------------------------------------------------------------------
// Dynamic layout
//
// Rather than hardcoding pixel offsets per platform, the layout is derived from
// the real display size. This lets a single code path render correctly on every
// target: basalt (144x168), chalk (180x180 round), emery (200x228) and
// gabbro (260x260 round). Shape-specific behaviour (round insets) still uses the
// PBL_ROUND compile-time define, as recommended by the Pebble SDK guides, while
// all dimensions scale with the actual screen.
// ---------------------------------------------------------------------------
typedef struct {
  int start_x;              // left edge of the 7-column day grid
  int day_width;            // width of one day column
  int header_height;        // height of the coloured header band
  int title_y;              // y offset of the month/year title text
  int week_labels_y;        // y offset of the weekday label row
  int week_labels_h;        // height of the weekday label row
  int grid_top;             // y where the first week row begins
  int day_height;           // height of one week row
  int current_day_radius;   // radius of the "today" highlight circle
  int day_circle_dy;        // vertical offset from cell top to glyph centre
  const char * title_font;
  const char * week_font;
  const char * day_font;
} CalLayout;

static CalLayout compute_layout(GRect bounds) {
  CalLayout L;
  int w = bounds.size.w;
  int h = bounds.size.h;

  // emery (200) and gabbro (260) are high-DPI; scale text up so it stays legible.
  bool large = (w >= 190);

  // Horizontal grid. Round displays inset the grid so the outer columns stay
  // inside the circle; rectangular displays use the full width.
#if defined(PBL_ROUND)
  int usable_w = (w * 4) / 5;
#else
  int usable_w = w - 4;
#endif
  L.day_width = usable_w / DAYS_PER_WEEK;
  L.start_x   = (w - L.day_width * DAYS_PER_WEEK) / 2;

  // Header band. 45/168 on basalt, scaled proportionally elsewhere.
  L.header_height = (h * 45) / 168;

  L.title_font = large ? FONT_KEY_GOTHIC_28_BOLD : FONT_KEY_GOTHIC_24_BOLD;
  L.week_font  = large ? FONT_KEY_GOTHIC_18      : FONT_KEY_GOTHIC_14;
  L.day_font   = large ? FONT_KEY_GOTHIC_24_BOLD : FONT_KEY_GOTHIC_18;

  L.title_y = large ? 3 : -1;

  L.week_labels_h = large ? 20 : 14;
  L.week_labels_y = L.header_height - L.week_labels_h - 1;

  // Week rows fill the space below the header. Round displays leave a bottom
  // margin so the last row stays inside the circle.
  L.grid_top = L.header_height - 2;
#if defined(PBL_ROUND)
  int grid_bottom = h - (h / 10);
#else
  int grid_bottom = h;
#endif
  L.day_height = (grid_bottom - L.grid_top) / (MAX_ROW_INDEX + 1);

  int cell_min = (L.day_width < L.day_height) ? L.day_width : L.day_height;
  L.current_day_radius = cell_min / 2;
  L.day_circle_dy = L.day_height / 2 + (large ? 3 : 2);

  return L;
}

static void start_drawing_month(struct tm * begin_month){
  memcpy(&day_to_draw, begin_month, sizeof(struct tm));

  while(day_to_draw.tm_wday != is_euro){
    day_to_draw.tm_mday--;
    mktime(&day_to_draw);
  }
}

static void set_next_month(int direction){
  current_offset += direction;
  next_direction = direction;
  memcpy(&next_begin_month, &current_begin_month, sizeof(struct tm));
  next_begin_month.tm_mon += direction;
  mktime(&next_begin_month);
}

static void next_day_of_month(){
  day_to_draw.tm_mday++;
  mktime(&day_to_draw);
}

static void draw_month(GContext * ctx, GRect bounds, int offset_y, struct tm current_tm, CalLayout L){
  char title[TITLE_MAX_LEN] = {'\0'};
  snprintf(title, TITLE_MAX_LEN, "%s %d", MONTH_NAMES[current_tm.tm_mon], current_tm.tm_year + TM_BEGIN_YEAR);

  // draw header
  graphics_context_set_fill_color(ctx, (GColor)header_color);
  graphics_fill_rect(ctx, GRect(bounds.origin.x, offset_y + bounds.origin.y, bounds.size.w, L.header_height), HEADER_CORNER_RADIUS, GCornersAll);
  graphics_context_set_text_color(ctx, (GColor)title_color);
  graphics_draw_text(ctx, title, fonts_get_system_font(L.title_font), GRect(bounds.origin.x, offset_y + bounds.origin.y + L.title_y, bounds.size.w, L.header_height), GTextOverflowModeFill, GTextAlignmentCenter, NULL);

  for(int i = 0; i < DAYS_PER_WEEK; ++i){
    int ii = (i + is_euro) % DAYS_PER_WEEK;
    uint8_t color = (ii == SUNDAY_INDEX || ii == SATURDAY_INDEX ? sat_sun_color : week_day_color);
    graphics_context_set_text_color(ctx, (GColor)color);
    graphics_draw_text(ctx, WEEK_LABELS[ii], fonts_get_system_font(L.week_font), GRect(L.start_x + L.day_width * i, offset_y + L.week_labels_y, L.day_width, L.week_labels_h), GTextOverflowModeFill, GTextAlignmentCenter, NULL);
  }

  // draw days
  int current_row = 0;
  start_drawing_month(&current_tm);
  do{
    int wday_index = day_to_draw.tm_wday - is_euro;
    if(wday_index < 0) wday_index = SATURDAY_INDEX;

    // draw current day circle
    if(day_to_draw.tm_mon == current_time.tm_mon && day_to_draw.tm_mday == current_time.tm_mday && day_to_draw.tm_year == current_time.tm_year){
      graphics_context_set_fill_color(ctx, (GColor)current_day_color);
      GPoint location = GPoint(L.start_x + wday_index * L.day_width + L.day_width / 2, offset_y + L.grid_top + current_row * L.day_height + L.day_circle_dy);
      graphics_fill_circle(ctx, location, L.current_day_radius);
      graphics_context_set_text_color(ctx, (GColor)current_day_text_color);
    }
    else if(day_to_draw.tm_mon != current_tm.tm_mon){
      graphics_context_set_text_color(ctx, (GColor)other_month_day_color);
    }
    else{
      graphics_context_set_text_color(ctx, (GColor)day_color);
    }

    char day[MAX_DAY_LEN] = {'\0'};
    snprintf(day, MAX_DAY_LEN, "%d", day_to_draw.tm_mday);
    GRect location = GRect(L.start_x + wday_index * L.day_width, offset_y + L.grid_top + current_row * L.day_height, L.day_width, L.day_height);
    graphics_draw_text(ctx, day, fonts_get_system_font(L.day_font), location, GTextOverflowModeFill, GTextAlignmentCenter, NULL);

    if(wday_index == SATURDAY_INDEX) ++current_row;
    next_day_of_month();
  }while(current_row <= MAX_ROW_INDEX);
}

static void update_proc(Layer * layer, GContext * ctx){
  Layer * window_layer = window_get_root_layer(main_window);
  GRect bounds = layer_get_bounds(window_layer);
  CalLayout L = compute_layout(bounds);

  if(next_direction == 0){
    draw_month(ctx, bounds, 0, current_begin_month, L);
  }
  else if(next_direction > 0){
    draw_month(ctx, bounds, 0, current_begin_month, L);
    draw_month(ctx, bounds, bounds.size.h, next_begin_month, L);
  }
  else if(next_direction < 0){
    draw_month(ctx, bounds, 0, next_begin_month, L);
    draw_month(ctx, bounds, bounds.size.h, current_begin_month, L);
  }
}

static void init_time(){
  if(persist_exists(IS_EURO_KEY)){
    is_euro = persist_read_int(IS_EURO_KEY);
  }
  else{
    persist_write_int(IS_EURO_KEY, is_euro);
  }

  struct tm * tmp_time;

  time_t now = time(NULL);
  tmp_time = localtime(&now);
  memcpy(&current_time, tmp_time, sizeof(struct tm));
  memcpy(&current_begin_month, &current_time, sizeof(struct tm));

  current_begin_month.tm_mday = 1;

  mktime(&current_begin_month);
}

void anim_stopped_handler(Animation *animation, bool finished, void *context){
  property_animation_destroy(property_animation);
  property_animation = NULL;

  next_direction = 0;
  memcpy(&current_begin_month, &next_begin_month, sizeof(struct tm));

  Layer * window_layer = window_get_root_layer(main_window);
  GRect frame = layer_get_frame(window_layer);
  layer_set_frame(main_layer, frame);
}

void animate(GRect start_frame, GRect end_frame){
  property_animation = property_animation_create_layer_frame(main_layer, &start_frame, &end_frame);
  animation_set_handlers((Animation *)property_animation, (AnimationHandlers){
    .stopped = anim_stopped_handler
  }, NULL);
  animation_schedule((Animation *)property_animation);
}

// ---------------------------------------------------------------------------
// Shared navigation actions. Both the hardware buttons and the touchscreen
// gestures route through these so behaviour stays identical across inputs.
// ---------------------------------------------------------------------------
static void go_next_month(void){
  if(animation_is_scheduled((Animation *)property_animation)) return;

  Layer * window_layer = window_get_root_layer(main_window);
  GRect bounds = layer_get_bounds(window_layer);

  GRect start_frame = GRect(0, 0, bounds.size.w, bounds.size.h * 2);
  GRect end_frame = GRect(0, -1 * bounds.size.h, bounds.size.w, bounds.size.h * 2);

  set_next_month(1);
  animate(start_frame, end_frame);
}

static void go_prev_month(void){
  if(animation_is_scheduled((Animation *)property_animation)) return;

  Layer * window_layer = window_get_root_layer(main_window);
  GRect bounds = layer_get_bounds(window_layer);

  GRect start_frame = GRect(0, -1 * bounds.size.h, bounds.size.w, bounds.size.h * 2);
  GRect end_frame = GRect(0, 0, bounds.size.w, bounds.size.h * 2);

  set_next_month(-1);
  animate(start_frame, end_frame);
}

static void go_today(void){
  if(animation_is_scheduled((Animation *)property_animation)) return;
  if(current_offset == 0) return;

  Layer * window_layer = window_get_root_layer(main_window);
  GRect bounds = layer_get_bounds(window_layer);

  GRect start_frame, end_frame;
  if(current_offset > 0){
    start_frame = GRect(0, -1 * bounds.size.h, bounds.size.w, bounds.size.h * 2);
    end_frame = GRect(0, 0, bounds.size.w, bounds.size.h * 2);
  }
  else{
    start_frame = GRect(0, 0, bounds.size.w, bounds.size.h * 2);
    end_frame = GRect(0, -1 * bounds.size.h, bounds.size.w, bounds.size.h * 2);
  }

  set_next_month(-1 * current_offset);
  current_offset = 0;
  animate(start_frame, end_frame);
}

static void toggle_euro(void){
  is_euro = !is_euro;
  persist_write_int(IS_EURO_KEY, is_euro);
  layer_mark_dirty(main_layer);
}

// ---------------------------------------------------------------------------
// Buttons
// ---------------------------------------------------------------------------
void down_single_click_handler(ClickRecognizerRef recognizer, void * context){
  go_next_month();
}

void up_single_click_handler(ClickRecognizerRef recognizer, void * context){
  go_prev_month();
}

void select_single_click_handler(ClickRecognizerRef recognizer, void * context){
  go_today();
}

void select_long_click_handler(ClickRecognizerRef recognizer, void * context){
  toggle_euro();
}

void config_provider(Window * window){
  window_single_click_subscribe(BUTTON_ID_DOWN, down_single_click_handler);
  window_single_click_subscribe(BUTTON_ID_UP, up_single_click_handler);
  window_single_click_subscribe(BUTTON_ID_SELECT, select_single_click_handler);
  window_long_click_subscribe(BUTTON_ID_SELECT, 2000, select_long_click_handler, NULL);
}

// ---------------------------------------------------------------------------
// Touch (emery & gabbro touchscreens; requires SDK 4.9+)
//
// The TouchService delivers raw touchdown/liftoff/move samples, so simple
// gesture recognition is done here:
//   * swipe up   -> next month      (mirrors the DOWN button)
//   * swipe down -> previous month  (mirrors the UP button)
//   * tap        -> jump to today   (mirrors the SELECT button)
// On platforms without a touchscreen touch_service_is_enabled() is false and no
// events are delivered, so this code is simply inert.
// ---------------------------------------------------------------------------
static int16_t touch_start_x = 0;
static int16_t touch_start_y = 0;
static bool touch_active = false;

static void touch_handler(const TouchEvent * event, void * context){
  switch(event->type){
    case TouchEvent_Touchdown:
      touch_start_x = event->x;
      touch_start_y = event->y;
      touch_active = true;
      break;

    case TouchEvent_Liftoff: {
      if(!touch_active) break;
      touch_active = false;

      int16_t dx = event->x - touch_start_x;
      int16_t dy = event->y - touch_start_y;
      int16_t adx = (dx < 0) ? -dx : dx;
      int16_t ady = (dy < 0) ? -dy : dy;

      if(ady >= SWIPE_MIN_PX && ady > adx){
        if(dy < 0){
          go_next_month();   // finger moved up -> reveal next month
        } else {
          go_prev_month();   // finger moved down -> reveal previous month
        }
      }
      else if(adx <= TAP_MAX_PX && ady <= TAP_MAX_PX){
        go_today();          // tap -> return to today
      }
      break;
    }

    case TouchEvent_PositionUpdate:
    default:
      break;
  }
}

static void main_window_load(Window * window){
  Layer * window_layer = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(window_layer);
  main_layer = layer_create(bounds);
  layer_set_update_proc(main_layer, update_proc);
  layer_add_child(window_layer, main_layer);

  // Enable touch input where the hardware supports it (emery, gabbro).
  touch_service_subscribe(touch_handler, NULL);
}

static void main_window_unload(Window * window){
  touch_service_unsubscribe();
  layer_destroy(main_layer);
}

static void init(){
  main_window = window_create();

  window_set_window_handlers(main_window, (WindowHandlers){
    .load = main_window_load,
    .unload = main_window_unload
  });

  window_stack_push(main_window, true);

  window_set_click_config_provider(main_window, (ClickConfigProvider)config_provider);

  init_time();
}

static void deinit(){
  window_destroy(main_window);
}

int main(void){
  init();
  app_event_loop();
  deinit();
}
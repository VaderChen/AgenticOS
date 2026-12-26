/* 以普通檔案模擬背光，跨程序驗證保存與還原。 */
#undef NDEBUG
#define main agenticos_desktop_main
#include "../linux/shell/platform.c"
#undef main
#include <assert.h>

int main(int argc, char **argv) {
  assert(argc == 3);
  assert(strlen(argv[2]) < sizeof backlight);
  strcpy(backlight,argv[2]);
  screen_awake = true;
  if (!strcmp(argv[1],"save")) {
    max_brightness = 255;
    assert(!display_brightness_load());
    assert(linux_set_brightness(65,false));
    wait_for_backlight();
    assert(read_number(backlight) == 166 && !display_brightness_load());
    /* 放開滑桿可保存同一個已預覽的值。 */
    assert(linux_set_brightness(65,true));
    wait_for_backlight();
    assert(display_brightness_load() == 65);
    assert(linux_set_brightness(100,false));
    wait_for_backlight();
    assert(read_number(backlight) == 255 && display_brightness_load() == 65);
  } else {
    assert(!strcmp(argv[1],"restore"));
    max_brightness = 1023;
    stored_percent = display_brightness_load();
    assert(stored_percent == 65);
    saved_brightness = brightness_raw((int)stored_percent);
    light_panel();
    assert(read_number(backlight) == 665 && linux_brightness() == 65);
    assert(!linux_set_brightness(0,true));
    strcpy(backlight,"/tmp");
    assert(linux_set_brightness(40,true));
    wait_for_backlight();
    assert(display_brightness_load() == 65);
  }
  return 0;
}

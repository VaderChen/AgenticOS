/* 在有 init 的隔離 Linux 容器執行。檢查桌面工具交付時區，並維持其他環境變數的隔離。 */
#undef NDEBUG
#include "../linux/monitor/monitor-view.c"
#include <assert.h>
#include <sys/wait.h>

static void check_zone(const char *value) {
  if (value) assert(!setenv("TZ",value,1));
  else assert(!unsetenv("TZ"));
  assert(!setenv("AGENTICOS_TEST_PRIVATE","private",1));
  char *args[]={"clock-test","child",NULL};
  int output;
  pid_t child=desktop_start_helper("/proc/self/exe",args,&output,false);
  assert(child>0);
  char result[512]={0};
  ssize_t length=read(output,result,sizeof result-1);
  assert(length>0);
  close(output);
  int status;
  assert(waitpid(child,&status,0)==child && WIFEXITED(status) && !WEXITSTATUS(status));
  assert(!strcmp(result,value && *value ? value : value ? "(empty)" : "(none)"));
}

int main(int argc,char **argv) {
  if (argc==2 && !strcmp(argv[1],"child")) {
    const char *value=getenv("TZ");
    assert(geteuid()!=0 && !getenv("AGENTICOS_TEST_PRIVATE"));
    fputs(value && *value ? value : value ? "(empty)" : "(none)",stdout);
    return 0;
  }
  check_zone("CST-8");
  check_zone("EST5EDT,M3.2.0/2,M11.1.0/2");
  check_zone("Asia/Kathmandu");
  check_zone("");
  check_zone(NULL);
  puts("一般帳號桌面子程序的時區、夏令時間、未設定、空值和其他環境變數隔離通過");
}

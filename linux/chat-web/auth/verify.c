// 由本機管理程序呼叫，沒有 setuid。密碼只經由標準輸入傳入。
#define _GNU_SOURCE
#include <crypt.h>
#include <pwd.h>
#include <shadow.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

int main(void) {
    char owner[128], user[128], secret[1026];
    FILE *f = fopen("/etc/agenticos/local-admin", "r");
    if (!f || !fgets(owner, sizeof owner, f)) return 1;
    fclose(f);
    owner[strcspn(owner, "\r\n")] = 0;
    if (!fgets(user,sizeof user,stdin) || !fgets(secret,sizeof secret,stdin)) return 1;
    user[strcspn(user,"\n")] = 0;
    secret[strcspn(secret,"\n")] = 0;
    if (!*secret || !*owner || strcmp(owner,user)) return 1;
    struct passwd *pw = getpwnam(owner);
    if (!pw || pw->pw_uid < 1000 || pw->pw_uid >= 65534 || !strcmp(owner,"agenticos") ||
        !strncmp(owner,"agenticos-",10) || !*pw->pw_shell || strstr(pw->pw_shell,"nologin") ||
        !strcmp(pw->pw_shell,"/bin/false")) return 1;
    struct spwd *sp = getspnam(owner);
    long today = time(NULL)/86400;
    if (!sp || !sp->sp_pwdp || sp->sp_pwdp[0]!='$' || sp->sp_lstchg==0 ||
        (sp->sp_expire>=0 && today>=sp->sp_expire) ||
        (sp->sp_max>=0 && sp->sp_lstchg>0 && today-sp->sp_lstchg>sp->sp_max)) return 1;
    const char *digest=crypt(secret,sp->sp_pwdp);
    explicit_bzero(secret,sizeof secret);
    if (!digest || strlen(digest)!=strlen(sp->sp_pwdp)) return 1;
    unsigned diff=0;
    for (size_t i=0;digest[i];++i) diff|=digest[i]^sp->sp_pwdp[i];
    return diff!=0;
}

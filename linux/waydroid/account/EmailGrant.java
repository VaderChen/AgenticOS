package os.agentic.accounts;

import java.util.List;

// 不將其他 Google API 的授權一併存入電子郵件地址的金庫項目。
final class EmailGrant {
    static final String EMAIL="https://www.googleapis.com/auth/userinfo.email";

    static boolean permitted(List<String> scopes) {
        if (scopes==null) return false;
        boolean email=false;
        for (String scope:scopes) {
            if (EMAIL.equals(scope) || "email".equals(scope)) email=true;
            else if (!"openid".equals(scope)) return false;
        }
        return email;
    }
}

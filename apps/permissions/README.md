# 檔案權限計算器

在開發工具中開啟「檔案權限計算器」，輸入三或四位八進位數字、九個權限符號，或直接勾選各組權限。可分別複製八進位與符號結果。重設會回到 `0644` 和遮罩 `022`。

「權限符號」也可直接貼上 `ls -l` 第一欄，例如 `drwxr-xr-x+` 或 `-rw-r--r--@`。只換算中間九位，複製時略過檔案類型和尾端的 `+`、`@` 或 `.`。不讀取 ACL、延伸屬性或安全性標籤。MCP 的 `permission_mode` 接受相同格式。

特殊位元包括 setuid、setgid 和 sticky。小寫 `s` 或 `t` 表示同時勾選執行位元，大寫 `S` 或 `T` 表示未勾選執行位元。

下方的 umask 預覽以檔案 `0666`、目錄 `0777` 為基準，清除遮罩指定的位元。例如遮罩 `027` 得到檔案 `0640`、目錄 `0750`。這項換算獨立於上方的勾選結果，不讀寫檔案、不變更程序遮罩，也未模擬預設 ACL 或應用程式另行指定的建立權限。

## 命令列

```sh
agenticos --permissions 0755
agenticos --permissions 'rwsr-x--T'
agenticos --permissions 'drwxr-xr-x+'
agenticos --permissions --umask 027
```

## 本機 MCP

執行 `agenticos --mcp --allow permission_mode,permission_umask` 啟動限定這兩個工具的服務。參數使用字串以保留前導零。

| 工具 | 參數 | 回傳 |
| --- | --- | --- |
| `permission_mode` | `{"mode":"0755"}` | 八進位、權限符號、三組權限與特殊位元 |
| `permission_umask` | `{"mask":"027"}` | 遮罩及檔案、目錄兩組換算結果 |

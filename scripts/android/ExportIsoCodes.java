import java.util.Locale;
import java.util.TreeMap;

// 匯出語言與地區的 ISO 二碼和三碼對照。使用 JDK 17 執行，Android 工作階段只讀表。
class ExportIsoCodes {
    public static void main(String[] args) {
        TreeMap<String,String> codes = new TreeMap<>();
        for (String code : Locale.getISOLanguages()) {
            codes.put(code, new Locale(code).getISO3Language());
        }
        for (String code : Locale.getISOCountries()) {
            codes.put(code, new Locale("", code).getISO3Country());
        }
        codes.forEach((two, three) -> {
            if (two.length() != 2 || three.length() != 3) {
                throw new IllegalStateException("無效的 ISO 對照");
            }
            System.out.println(two + "\t" + three);
        });
    }
}

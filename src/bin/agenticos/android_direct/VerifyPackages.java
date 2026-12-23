// 選用的匯入工具。只在 APK 啟動前使用 SDK 的 apksig，不載入 APK 的類別。
import com.android.apksig.ApkVerifier;
import java.io.File;
import java.security.cert.X509Certificate;
import java.util.Base64;
import java.util.List;

class VerifyPackages {
    private static String encoded(List<X509Certificate> certificates) throws Exception {
        var entries = new java.util.ArrayList<String>();
        for (var certificate : certificates) {
            entries.add(Base64.getEncoder().encodeToString(certificate.getEncoded()));
        }
        return String.join(",", entries);
    }
    public static void main(String[] args) throws Exception {
        int api = Integer.parseInt(args[0]);
        for (int i = 1; i < args.length; ++i) {
            var result = new ApkVerifier.Builder(new File(args[i]))
                    .setMinCheckedPlatformVersion(api).setMaxCheckedPlatformVersion(api)
                    .build().verify();
            if (!result.isVerified() || result.getSignerCertificates().isEmpty()) {
                throw new SecurityException("第 " + i + " 份 APK 驗簽未通過");
            }
            var signers = result.getSignerCertificates();
            var lineage = result.getSigningCertificateLineage();
            var history = lineage == null ? List.<X509Certificate>of() : lineage.getCertificatesInLineage();
            // 只輸出該 API 實際使用的簽署者及其前身，排除來源戳記和其他平台的輪替憑證。
            if (!history.isEmpty()) {
                int end = history.indexOf(signers.get(0));
                if (end < 0 || signers.size() != 1) throw new SecurityException("無效的簽章輪替紀錄");
                history = history.subList(0, end + 1);
            }
            System.out.println(encoded(signers) + "|" + encoded(history));
        }
    }
}

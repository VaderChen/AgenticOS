package android.hardware.display;

import android.view.Display;

// 只把兩個列舉方法合入單顯示器 ATL，getDisplay 仍由執行環境提供。
public abstract class DisplayManager {
    public abstract Display getDisplay(int id);

    public Display[] getDisplays() {
        Display primary = getDisplay(Display.DEFAULT_DISPLAY);
        return primary == null ? new Display[0] : new Display[]{primary};
    }

    public Display[] getDisplays(String category) {
        // 私有 Xvnc 工作階段沒有可供簡報投影的第二個顯示器。
        return category == null ? getDisplays() : new Display[0];
    }
}

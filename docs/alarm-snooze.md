# 鬧鐘的稍後提醒

在「時鐘」的鬧鐘頁面選取正在響鈴的鬧鐘。按上方的 5、9、15 或 30 分鐘按鈕，從按下的時間起算，再次提醒一次。按勾號可直接停止這次響鈴。

稍後提醒尚未到期時，按該列開關旁的叉號，或選取該列後按 Z，即可取消這次提醒。單次鬧鐘會停止，每週鬧鐘仍會按照原本排程響鈴。要關閉整個排程，請使用右側開關。

## CLI 與本機 MCP

在已解鎖的桌面使用 `agenticos --alarm list --json` 或 `desktop_alarms` 取得編號和響鈴狀態。以下以編號 6 為例。

| 操作 | CLI | `desktop_control_alarm` 參數 |
|---|---|---|
| 延後 5 分鐘 | `agenticos --alarm snooze-5 6` | `{"action":"snooze-5","id":"6"}` |
| 延後 9 分鐘 | `agenticos --alarm snooze 6` | `{"action":"snooze","id":"6"}` |
| 延後 15 分鐘 | `agenticos --alarm snooze-15 6` | `{"action":"snooze-15","id":"6"}` |
| 延後 30 分鐘 | `agenticos --alarm snooze-30 6` | `{"action":"snooze-30","id":"6"}` |
| 取消稍後提醒 | `agenticos --alarm cancel-snooze 6` | `{"action":"cancel-snooze","id":"6"}` |
| 停止當次響鈴 | `agenticos --alarm dismiss 6` | `{"action":"dismiss","id":"6"}` |

只有響鈴中的鬧鐘能延後。取消稍後提醒後，`snoozed_until_unix_seconds` 不再有值。若已再次響鈴，使用 `dismiss` 停止。

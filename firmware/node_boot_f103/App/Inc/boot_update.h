#ifndef BUSOTA_BOOT_UPDATE_H
#define BUSOTA_BOOT_UPDATE_H

#include "boot_meta.h"

/* W4 Bootloader B->A 搬运结果 */
#define BOOT_UPDATE_OK            0
#define BOOT_UPDATE_ERR_PARAM     (-1)
#define BOOT_UPDATE_ERR_B_STATE   (-2)
#define BOOT_UPDATE_ERR_B_SIZE    (-3)
#define BOOT_UPDATE_ERR_B_CRC     (-4)
#define BOOT_UPDATE_ERR_B_VECTOR  (-5)
#define BOOT_UPDATE_ERR_ERASE     (-6)
#define BOOT_UPDATE_ERR_WRITE     (-7)
#define BOOT_UPDATE_ERR_A_CRC     (-8)
#define BOOT_UPDATE_ERR_A_VECTOR  (-9)
#define BOOT_UPDATE_ERR_META      (-10)

/* 在 boot_target=B 时调用：
 * 1) 校验 B 区状态/size/CRC16/向量表（向量按 A 区运行地址窗口校验）
 * 2) 按 1KB 页擦除 A 并从 B 搬运（末页奇数长度高字节补 0xFF）
 * 3) 校验 A 区 CRC16/向量表
 * 4) 元数据切换：target=A、slot A 取 B 信息、slot B 清空、copy_progress=0
 * 成功返回 BOOT_UPDATE_OK；失败返回负错误码且不修改元数据（B 区保持不变，可重试）。 */
int boot_update_install_b(const boot_meta_t *meta);

/* 错误码对应的日志文本 */
const char *boot_update_reason(int result);

#endif /* BUSOTA_BOOT_UPDATE_H */

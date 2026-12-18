#ifndef BUSOTA_BOOT_UPDATE_H
#define BUSOTA_BOOT_UPDATE_H

#include "boot_meta.h"

/* W4/W6 Bootloader 安装、交换与回滚结果 */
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
#define BOOT_UPDATE_ERR_NO_BACKUP (-11)
#define BOOT_UPDATE_ERR_TRIAL     (-12)

/* 续跑掉电中断的 A/B 交换并提交最终元数据；无交换进行中返回 BOOT_UPDATE_OK。
 * meta 原地更新为交换完成后的元数据。 */
int boot_update_resume_swap(boot_meta_t *meta);

/* boot_target=B 时调用（W4 兼容公开入口）：
 * 1) 校验 B 区状态/size/CRC16/向量表（状态允许 VALID 或 TRIAL）
 * 2) 若 A 区存在有效旧镜像：A/B 整区 swap，A=新镜像 TRIAL、B=旧镜像 VALID 备份
 *    否则（首次安装）按 1KB 页拷贝 B->A，A=新镜像 VALID、B 清空
 * 3) 元数据切换 target=A，清交换字段；成功返回 BOOT_UPDATE_OK 并原地更新 meta。
 * 掉电后由 boot_update_resume_swap() 按元数据日志续跑；失败返回负错误码。 */
int boot_update_install_b(boot_meta_t *meta);

/* target=A、slot A=TRIAL 时回滚：校验 B 区旧镜像备份后将 B(old) 与 A(new) 整区换回，
 * 元数据置 A=旧镜像 VALID、B 清空、target=A。成功返回 BOOT_UPDATE_OK 并更新 meta。 */
int boot_update_rollback(boot_meta_t *meta);

/* 错误码对应的日志文本 */
const char *boot_update_reason(int result);

#endif /* BUSOTA_BOOT_UPDATE_H */

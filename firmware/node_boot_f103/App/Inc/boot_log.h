#ifndef BUSOTA_BOOT_LOG_H
#define BUSOTA_BOOT_LOG_H

/* Bootloader 专用最小日志：不引入 libc vsnprintf，节省 8KB Boot 区空间。
 * 支持 %s、%u、%lu、%x、%X、%04X、%08lX 格式（宽度前导 0 补零）。 */
void boot_log_printf(const char *fmt, ...);

#endif /* BUSOTA_BOOT_LOG_H */

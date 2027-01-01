#define TCC_VERSION "0.9.28rc-bishop"
#define TCC_TARGET_X86_64 1
#define CONFIG_TCC_STATIC 1
#define CONFIG_TCC_STATIC_LINK 1
#define CONFIG_TCC_SEMLOCK 0
#define CONFIG_TCC_BACKTRACE 0
#define CONFIG_TCC_BCHECK 0
#define CONFIG_TCC_ELFINTERP "-"
#define CONFIG_RUNMEM_LOW 1
#define CONFIG_TCC_SYSINCLUDEPATHS "{B}/include:" CONFIG_SYSROOT "/usr/lib/bishop/include"
#define CONFIG_TCC_LIBPATHS "{B}:" CONFIG_SYSROOT "/usr/lib/bishop"
#define CONFIG_TCC_CRTPREFIX CONFIG_SYSROOT "/usr/lib/bishop"
#ifndef CONFIG_TCCDIR
#define CONFIG_TCCDIR "/usr/lib/tcc"
#endif

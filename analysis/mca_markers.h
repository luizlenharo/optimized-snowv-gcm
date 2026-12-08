#ifndef MCA_MARKERS_H
#define MCA_MARKERS_H

#ifdef MCA_MARKERS
#define MCA_BEGIN(name) __asm__ volatile("# LLVM-MCA-BEGIN " name)
#define MCA_END(name)   __asm__ volatile("# LLVM-MCA-END " name)
#else
#define MCA_BEGIN(name) do { } while (0)
#define MCA_END(name)   do { } while (0)
#endif

#endif

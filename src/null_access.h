/* Loads and stores of ARM64 code through a null pointer, done without memory: a load gives zero, a store
 * does nothing, address registers move on as usual. For games whose data is damaged: the port leaves broken
 * resources out, and code that expects them then reads through pointers that were never set.
 * Plain C over a register file, so that the host tests can run it. */
#pragma once
#include <stdint.h>
#include <string.h>
typedef struct { uint64_t x[32]; /* x31: the stack pointer */ unsigned char v[32][16]; } NullAccessRegs;
/* Returns 1 when `op` is a memory access that was handled; the program counter then moves on by 4. */
static inline int null_access(uint32_t op, NullAccessRegs *r) {
    const unsigned size=op>>30, vector=op>>26&1, rn=op>>5&31, rt=op&31, rt2=op>>10&31, rs=op>>16&31;
#define NULL_ZERO(reg) do { if ((reg)!=31) r->x[reg]=0; } while (0)
    if ((op & 0xffffffe0u)==0xd50b7420u) return 1; /* dc zva */
    if ((op & 0x3a000000u)==0x38000000u) { /* one register */
        const unsigned opc=op>>22&3;
        if (!(op & 0x01000000u)) {
            const unsigned mode=op>>10&3;
            if (op & 0x00200000u) {
                if (mode==0 && !vector) { NULL_ZERO(rt); return 1; } /* atomic operations, ldapr */
                if (mode!=2) return 0;                                /* register offset otherwise */
            } else if (mode & 1) { /* post- and pre-index */
                const int64_t offset=(int64_t)((op>>12&0x1ff)^0x100)-0x100;
                r->x[rn]+=(uint64_t)offset;
            }
        }
        if (vector) { if (opc & 1) memset(r->v[rt],0,16); return 1; }
        if (opc && !(size==3 && opc==2)) NULL_ZERO(rt); /* size 3, opc 2: prefetch */
        return 1;
    }
    if ((op & 0x3f200c00u)==0x19000000u) { /* ldapur, stlur */
        const unsigned opc=op>>22&3;
        if (opc) NULL_ZERO(rt);
        return 1;
    }
    if ((op & 0x3a000000u)==0x28000000u) { /* two registers */
        const unsigned mode=op>>23&3;
        const int64_t scale=vector ? 4<<size : size==2 ? 8 : 4;
        if (size==3) return 0;
        if (op & 0x00400000u) {
            if (vector) { memset(r->v[rt],0,16); memset(r->v[rt2],0,16); }
            else { NULL_ZERO(rt); NULL_ZERO(rt2); }
        }
        if (mode & 1) r->x[rn]+=(uint64_t)(((int64_t)((op>>15&0x7f)^0x40)-0x40)*scale);
        return 1;
    }
    if ((op & 0x3f000000u)==0x08000000u) { /* exclusive, ordered, compare and swap */
        const int ordered=op>>23&1, load=op>>22&1, pair=op>>21&1;
        if (ordered && !pair) { if (load) NULL_ZERO(rt); }
        else if (ordered) NULL_ZERO(rs);                                       /* cas: what was there */
        else if (pair && size<2) { NULL_ZERO(rs); NULL_ZERO(rs|1); }          /* casp */
        else if (load) { NULL_ZERO(rt); if (pair) NULL_ZERO(rt2); }
        else NULL_ZERO(rs);                                                    /* store exclusive: done */
        return 1;
    }
    if ((op & 0xbe000000u)==0x0c000000u) { /* structures of vector registers */
        const int single=op>>24&1, post=op>>23&1, load=op>>22&1, whole=op>>30&1;
        unsigned count, bytes;
        if (!single) {
            static const unsigned char registers[16]={4,0,4,0,3,0,3,1,2,0,2};
            if (op & 0x00200000u) return 0;
            count=registers[op>>12&15]; bytes=count*(whole ? 16 : 8);
            if (!count) return 0;
            if (load) for (unsigned i=0;i<count;++i) memset(r->v[(rt+i)&31],0,16);
        } else {
            const unsigned opcode=op>>13&7, s=op>>12&1, part=op>>10&3;
            count=((opcode&1)<<1 | (op>>21&1))+1;
            unsigned width, lane;
            if (opcode>=6) { width=1u<<part; lane=16; }
            else if (opcode<2) { width=1; lane=(unsigned)whole<<3 | s<<2 | part; }
            else if (opcode<4) { width=2; lane=(unsigned)whole<<2 | s<<1 | part>>1; }
            else if (part&1) { width=8; lane=(unsigned)whole; }
            else { width=4; lane=(unsigned)whole<<1 | s; }
            bytes=count*width;
            if (load) for (unsigned i=0;i<count;++i) {
                if (lane==16) memset(r->v[(rt+i)&31],0,16); else memset(r->v[(rt+i)&31]+lane*width,0,width);
            }
        }
        if (post) r->x[rn]+=rs==31 ? bytes : r->x[rs];
        return 1;
    }
#undef NULL_ZERO
    return 0;
}

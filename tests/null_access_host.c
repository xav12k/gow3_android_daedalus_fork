/* Reads lines "<opcode hex> <what is expected>" made by test_bionic_null_access.py and checks them. */
#include "src/null_access.h"
#include <stdio.h>
#include <stdlib.h>
int main(void) {
    char line[256]; int failed=0, lines=0;
    while (fgets(line,sizeof(line),stdin)) {
        char *at=line; const uint32_t op=(uint32_t)strtoul(at,&at,16);
        NullAccessRegs r, want; memset(&r,0,sizeof(r));
        for (int i=0;i<32;++i) { r.x[i]=0x1000+(uint64_t)i; memset(r.v[i],0xa0+i,16); }
        want=r;
        int handled=1;
        for (char *t=strtok(at," \n");t;t=strtok(NULL," \n")) {
            int reg, lane, width; long long add;
            if (!strcmp(t,"unhandled")) handled=0;
            else if (sscanf(t,"x%d+=%lld",&reg,&add)==2) want.x[reg]+=(uint64_t)add;
            else if (sscanf(t,"v%d[%d*%d]=0",&reg,&lane,&width)==3) memset(want.v[reg]+lane*width,0,(size_t)width);
            else if (sscanf(t,"x%d=0",&reg)==1) want.x[reg]=0;
            else if (sscanf(t,"v%d=0",&reg)==1) memset(want.v[reg],0,16);
        }
        const int got=null_access(op,&r);
        ++lines;
        if (got!=handled || (got && memcmp(&r,&want,sizeof(r)))) { printf("WRONG %08x%s",op,line+8); ++failed; }
    }
    printf("%d instructions, %d wrong\n",lines,failed);
    return failed!=0;
}

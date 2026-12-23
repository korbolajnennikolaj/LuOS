/* SPDX-License-Identifier: MIT */
/* A valid SPIR-V module may load an uninitialized function temporary. Don't
 * rely on a driver to scrub it. On the first (least-initialized) entry to each block, intersect
 * initialized-object sets at all predecessors before processing each block.
 * A partial write to a local composite does not initialize the whole value. */
#define B_TRACK 256u
struct b_bits {uint64_t w[B_TRACK/64];};
struct b_flow {struct b_bits incoming[B_BLOCKS],global,required,now;bool seen[B_BLOCKS];int16_t block[B_IDS],slot[B_IDS];uint32_t root[B_IDS];bool whole[B_IDS],position[B_IDS];};
static void flag(struct b_bits *b,unsigned bit){b->w[bit/64]|=UINT64_C(1)<<(bit%64);}
static bool has(const struct b_bits *b,unsigned bit){return !!(b->w[bit/64]&(UINT64_C(1)<<(bit%64)));}
static bool propagate(struct b_flow *f,uint32_t label){if(label>=B_IDS||f->block[label]<0)return false;
    unsigned l=(unsigned)f->block[label];if(!f->seen[l]){f->incoming[l]=f->now;f->seen[l]=true;}
    else for(unsigned j=0;j<B_TRACK/64;j++)f->incoming[l].w[j]&=f->now.w[j];return true;}
static bool check_flow(struct b_pass *p){
    struct b_flow *f=calloc(1,sizeof(*f));if(!f)return false;bool ok=false;unsigned tracked=0,blocks=0;
    memset(f->block,0xff,sizeof(f->block));memset(f->slot,0xff,sizeof(f->slot));
    for(size_t pos=5;pos<p->size;){const uint32_t *a=p->w+pos;unsigned n=a[0]>>16,op=a[0]&65535;
        if(op==O_LABEL){if(blocks==B_BLOCKS)goto done;f->block[a[1]]=blocks++;}
        else if(op==O_VAR){uint32_t id=a[2];f->root[id]=id;f->whole[id]=true;
            if(a[3]==S_PRIVATE||a[3]==S_LOCAL||a[3]==S_OUTPUT){if(tracked==B_TRACK)goto done;f->slot[id]=tracked;
                if(a[3]==S_OUTPUT){flag(&f->required,tracked);if(n>4)goto done;}
                if(a[3]==S_PRIVATE&&n==5)flag(&f->global,tracked);
                tracked++;}}
        pos+=n;
    }
    int block=-1;bool terminated=false;
    for(size_t pos=5;pos<p->size;){const uint32_t *a=p->w+pos;unsigned n=a[0]>>16,op=a[0]&65535;
        if(op==O_LABEL){block=f->block[a[1]];if(!block)f->now=f->global;else if(f->seen[block])f->now=f->incoming[block];else goto done;terminated=false;}
        else if(op==O_VAR&&a[3]==S_LOCAL&&n==5)flag(&f->now,(unsigned)f->slot[a[2]]);
        else if(op==O_ACCESS||op==O_INACCESS){uint32_t base=a[3];if(!f->root[base])goto done;f->root[a[2]]=f->root[base];
            uint32_t variable=f->root[base],rt=p->id[variable].type,ty=p->w[p->id[rt].off+3];
            if(p->w[p->id[variable].off+3]==S_OUTPUT&&p->id[ty].op==O_STRUCT){
                if(base!=variable||n!=5||p->id[a[4]].op!=O_CONST)goto done;
                uint32_t member_id=p->w[p->id[a[4]].off+3];struct b_member *m=member(p,ty,member_id,false);
                if(!m||!m->builtin||m->builtin_kind!=0)goto done;f->position[a[2]]=true;}}
        else if(op==O_LOAD){uint32_t root=f->root[a[3]];if(!root)goto done;int slot=f->slot[root];if(slot>=0&&!has(&f->now,(unsigned)slot))goto done;}
        else if(op==O_STORE){uint32_t root=f->root[a[1]];if(!root)goto done;int slot=f->slot[root];
            if(slot<0)goto done;if(f->whole[a[1]]||f->position[a[1]])flag(&f->now,(unsigned)slot);}
        else if(op==249){
            /* A proven counted-loop back edge cannot introduce a less
             * initialized state: there is no undef/invalidation operator
             * and no unchecked loads or stores. Forward (first-entry)
             * predecessors alone are therefore the conservative meet. */
            if(p->id[a[1]].off>pos&&!propagate(f,a[1]))goto done;terminated=true;}
        else if(op==250){if(!propagate(f,a[2])||!propagate(f,a[3]))goto done;terminated=true;}
        else if(op==251){if(!propagate(f,a[2]))goto done;for(unsigned i=4;i<n;i+=2)if(!propagate(f,a[i]))goto done;terminated=true;}
        else if(op==253){for(unsigned i=0;i<B_TRACK/64;i++)if(f->required.w[i]&~f->now.w[i])goto done;terminated=true;}
        else if(op==252)terminated=true;
        pos+=n;
    }
    ok=block>=0&&terminated;
done:free(f);return ok;
}

/* SPDX-License-Identifier: MIT */
/* Accept only a canonical signed-i32 counted loop. Both the original and
 * the exact optimized binary must prove an induction start, upper bound
 * and increment, and have no other backward CFG edge. A strictly finite
 * expanded-instruction budget is applied across nested loops. */
static bool iconst(const struct b_pass *p,uint32_t id,uint32_t type,int32_t *out){
    if(!id||id>=p->bound)return false;
    const struct b_id *v=p->id+id;
    if(v->op!=O_CONST||v->wc!=4||v->type!=type)return false;
    memcpy(out,p->w+v->off+3,4);return true;
}
/* GLSL.std.450 SClamp returns min(max(x,lo),hi) for signed integers.
 * Both clamps must be defined and constant: no reliance on an untrusted
 * push/UBO input for a termination proof. inspect validates the import
 * again on this exact module. */
static bool upper_i32(const struct b_pass *p,uint32_t id,uint32_t type,int32_t *hi){
    if(iconst(p,id,type,hi))return true;
    if(!id||id>=p->bound)return false;
    const struct b_id *e=p->id+id;const uint32_t *a=p->w+e->off;
    if(e->op!=12||e->wc!=8||e->type!=type||a[4]!=45||a[3]>=p->bound)return false;
    const struct b_id *import=p->id+a[3];int32_t lo=0;
    return import->op==11&&import->wc>=3&&literal(p->w+import->off+2,import->wc-2,"GLSL.std.450")&&
        iconst(p,a[6],type,&lo)&&iconst(p,a[7],type,hi)&&lo<=*hi;
}
static bool label_bounds(const struct b_pass *p,uint32_t id,size_t *off){
    if(!id||id>=p->bound||p->id[id].op!=O_LABEL)return false;
    *off=p->id[id].off;return true;
}
static bool proven_loops(struct b_pass *p){
    uint32_t label=0;
    for(size_t at=5;at<p->size;){
        const uint32_t *a=p->w+at;unsigned n=a[0]>>16,op=a[0]&65535;
        if(op==O_LABEL)label=a[1];
        if(op==246){
            if(!(p->features&LUOS_SHADER_PROVEN_LOOPS)||p->nf!=1||p->nl>=8||n!=4||a[3]>1)return false;
            size_t h=0,m=0,c=0;
            if(!label_bounds(p,label,&h)||!label_bounds(p,a[1],&m)||!label_bounds(p,a[2],&c)||!(h<at&&at<c&&c<m))return false;
            size_t branch=at+n;if(branch+4>p->size)return false;
            const uint32_t *br=p->w+branch;size_t body=0;
            if((br[0]&65535)!=250||(br[0]>>16)!=4||br[3]!=a[1]||!label_bounds(p,br[2],&body)||body<=branch||body>c)return false;
            if(!br[1]||br[1]>=p->bound)return false;const struct b_id *cmp=p->id+br[1];
            if((cmp->op!=177&&cmp->op!=179)||cmp->wc!=5||cmp->off<=h||cmp->off>=at)return false;
            const uint32_t *args=p->w+cmp->off;
            if(!args[3]||args[3]>=p->bound)return false;const struct b_id *phi=p->id+args[3];const uint32_t *ph=p->w+phi->off;
            if(phi->op!=245||phi->wc!=7||phi->off<=h||phi->off>=cmp->off||scalar(p,phi->type)!=2)return false;
            uint32_t pre=0,init=0,next=0;
            if(ph[4]==a[2]){pre=ph[6];init=ph[5];next=ph[3];}
            else if(ph[6]==a[2]){pre=ph[4];init=ph[3];next=ph[5];}else return false;
            size_t prepos=0;if(!label_bounds(p,pre,&prepos)||prepos>=h||!next||next>=p->bound)return false;
            int32_t lo=0,hi=0,step=0;if(!iconst(p,init,phi->type,&lo)||!upper_i32(p,args[4],phi->type,&hi))return false;
            /* On an inclusive limit the final increment must still fit i32. */
            if(cmp->op==179&&hi==INT32_MAX)return false;
            int64_t trips=(int64_t)hi-lo+(cmp->op==179);if(trips<0)trips=0;if(trips>64)return false;
            const struct b_id *inc=p->id+next;const uint32_t *iv=p->w+inc->off;
            if(inc->op!=128||inc->wc!=5||inc->type!=phi->type||inc->off<=c||inc->off>=m)return false;
            uint32_t one=iv[3]==args[3]?iv[4]:iv[4]==args[3]?iv[3]:0;
            if(!iconst(p,one,phi->type,&step)||step!=1)return false;
            size_t back=c+2;
            for(;back<m;){const uint32_t *v=p->w+back;unsigned k=v[0]&65535;
                if(k==249)break;if(k==O_LABEL||(k>=246&&k<=255))return false;back+=v[0]>>16;}
            if(back>=m||p->w[back]!=(2u<<16|249)||p->w[back+1]!=label||inc->off>=back)return false;
            for(unsigned i=0;i<p->nl;i++){const struct b_loop *outer=p->loop+i;
                if(h<outer->end&&m>outer->end)return false;}
            p->loop[p->nl++]=(struct b_loop){(uint32_t)h,(uint32_t)m,(uint32_t)back,pre,label,(uint32_t)trips+1};
        }
        at+=n;
    }
    if(!p->nl)return true;
    uint32_t cost=0;
    for(size_t at=5;at<p->size;){const uint32_t *a=p->w+at;unsigned n=a[0]>>16,op=a[0]&65535;
        uint32_t factor=1;
        for(unsigned i=0;i<p->nl;i++){const struct b_loop *l=p->loop+i;if(at>=l->start&&at<l->end){
            if(factor>B_INST/l->weight)return false;factor*=l->weight;}}
        if(factor>B_INST-cost)return false;cost+=factor;
        if(op==O_LABEL)label=a[1];
        if(op==249||op==250||op==251){
            unsigned end=op==249?2:op==250?4:n;
            for(unsigned j=op==249?1:2;j<end;j+=(op==251?2:1)){
                uint32_t dest=a[j];size_t to=0;if(!label_bounds(p,dest,&to))return false;
                bool legal=to>at;for(unsigned i=0;i<p->nl;i++){const struct b_loop *l=p->loop+i;
                    if(to>l->start&&to<l->end&&(at<l->start||at>=l->end))return false;
                    if(dest==l->head){if(at==l->back&&op==249)legal=true;else if(label!=l->pre)return false;}}
                if(!legal)return false;
            }
        }
        at+=n;
    }
    return true;
}

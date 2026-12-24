#include "ina_pipeline.h"
#include "ina_feather_layout.h"
#include <stdlib.h>
#include <string.h>
#define MAXN 1024
static InaTLNode *pool[MAXN]; static int pool_n;
static struct { InaTLRect frame; int kind; const char *label; } hits[MAXN];
static int hit_n;
static InaFeatherLayout feather_lay; /* labels for feather hit rects */
static InaTLNode *alloc_node(void){
 if(pool_n>=MAXN) return NULL;
 InaTLNode *n=calloc(1,sizeof(*n)); if(n) pool[pool_n++]=n; return n;
}
static InaTLNode *convert(const InaSvtNode *s){
 InaTLNode *n=alloc_node(); if(!n) return NULL;
 InaSvtKind k=ina_svt_kind(s);
 size_t cc=ina_svt_child_count(s);
 if(k==INA_SVT_IMAGE){
   /* An image is an icon, never its system name as text. */
   *n=ina_tl_box(36,36,(InaTLColor){220,232,255,255});
   n->corner_radius=8;
 } else if(k==INA_SVT_TEXT||k==INA_SVT_BUTTON){
   const char *label=ina_svt_label(s);
   if(!ina_feather_is_human_label(label) &&
      ina_feather_label_for_system_image(label)[0])
     label=ina_feather_label_for_system_image(label);
   *n=ina_tl_text(label[0]?label:ina_svt_kind_name(k),
                  k==INA_SVT_BUTTON?3:2,(InaTLColor){20,20,20,255});
   if(k==INA_SVT_BUTTON){n->background=(InaTLColor){0,122,255,255};
     n->color=(InaTLColor){255,255,255,255};n->bold=1;
     n->padding=(InaTLInsets){16,24,16,24};n->corner_radius=14;n->min_h=64;}
 } else if(k==INA_SVT_SPACER||k==INA_SVT_DIVIDER||k==INA_SVT_EMPTY){
   *n=ina_tl_box(-1,k==INA_SVT_DIVIDER?1:16,(InaTLColor){200,200,200,k==INA_SVT_DIVIDER?255:0});
 } else {
   InaTLNode **kids=NULL;
   if(cc){kids=calloc(cc,sizeof(*kids)); if(!kids) return NULL;}
   size_t m=0;
   for(size_t i=0;i<cc;i++){InaTLNode *c=convert(ina_svt_child(s,i)); if(c) kids[m++]=c;}
   double sp=ina_svt_has_spacing(s)?ina_svt_spacing(s):8;
   *n=(k==INA_SVT_HSTACK)?ina_tl_hstack(kids,m,sp):ina_tl_vstack(kids,m,sp);
   n->padding=(InaTLInsets){12,16,12,16};
 }
 for(size_t i=0;i<ina_svt_modifier_count(s);i++){
   const InaSvtModifier *mod=ina_svt_modifier(s,i);
   if(mod->kind==INA_SVT_MOD_PADDING) n->padding=(InaTLInsets){mod->value,mod->value,mod->value,mod->value};
   if(mod->kind==INA_SVT_MOD_BACKGROUND) n->background=(InaTLColor){(unsigned char)(mod->r*255),(unsigned char)(mod->g*255),(unsigned char)(mod->b*255),255};
   if(mod->kind==INA_SVT_MOD_FONT_SIZE && mod->value>0){
     int sc=(int)(mod->value/7.0+0.5); /* 28pt title -> scale 4, not 3 */
     n->scale=sc<2?2:sc>6?6:sc;
     if(mod->value>=24) n->bold=1;
   }
 }
 return n;
}
static void collect(const InaSvtNode *s, InaTLNode *n){
 if(!s||!n||hit_n>=MAXN) return;
 hits[hit_n].frame=n->frame; hits[hit_n].kind=ina_svt_kind(s);
 hits[hit_n].label=ina_svt_label(s); hit_n++;
 if(ina_svt_is_container(ina_svt_kind(s)))
   for(size_t i=0;i<ina_svt_child_count(s)&&i<n->child_count;i++)
     collect(ina_svt_child(s,i),n->children[i]);
}
/* Feather-shaped tree? Captured strings include a canonical tab, a
   system-image name, or the Add Source action. Then render the real
   full-screen layout (nav title/list/tab bar) instead of a string
   dump, decoding labels from image names. */
static struct {
  InaFeatherTabInput tabs[INA_FEATHER_MAX_TABS]; int tab_n;
  const char *title; const char *action; int feather;
} scan;
static void scan_node(const InaSvtNode *s){
 if(!s) return;
 const char *label=ina_svt_label(s), *detail=ina_svt_detail(s);
 InaSvtKind k=ina_svt_kind(s);
 if(k==INA_SVT_IMAGE && scan.tab_n<INA_FEATHER_MAX_TABS){
   scan.tabs[scan.tab_n].title=label;
   scan.tabs[scan.tab_n].system_image=detail[0]?detail:label;
   scan.tab_n++; scan.feather=1;
 } else if(label[0]){
   const char *mapped=ina_feather_label_for_system_image(label);
   if(mapped[0] && !ina_feather_is_human_label(label)){
     if(scan.tab_n<INA_FEATHER_MAX_TABS){
       scan.tabs[scan.tab_n].title=NULL;
       scan.tabs[scan.tab_n].system_image=label; scan.tab_n++;
     }
     scan.feather=1;
   } else if(!strcmp(label,"Library")||!strcmp(label,"Certificates")||
             !strcmp(label,"Sources")||!strcmp(label,"Settings")){
     if(!scan.title) scan.title=label;
     if(scan.tab_n<INA_FEATHER_MAX_TABS){
       scan.tabs[scan.tab_n].title=label;
       scan.tabs[scan.tab_n].system_image=NULL; scan.tab_n++;
     }
     scan.feather=1;
   } else if(!strncmp(label,"Add ",4)||!strcmp(label,"Import")){
     scan.action=label; scan.feather=1;
   } else if(!scan.title && ina_feather_is_human_label(label)){
     scan.title=label;
   }
 }
 for(size_t i=0;i<ina_svt_child_count(s);i++) scan_node(ina_svt_child(s,i));
}
int ina_pipeline_render(const InaSvtNode *tree, InaTLFramebuffer *fb){
 if(!tree||!fb||!fb->pixels) return 0;
 for(int i=0;i<pool_n;i++){free(pool[i]->children);free(pool[i]);}
 pool_n=0; hit_n=0;
 memset(&scan,0,sizeof(scan));
 scan_node(tree);
 if(scan.feather && fb->width>=200 && fb->height>=400){
   int n=ina_feather_render_fb(fb,scan.title,scan.action,
                               scan.tabs,scan.tab_n,&feather_lay);
   if(n>0){
     hits[hit_n].frame=feather_lay.action_frame;
     hits[hit_n].kind=INA_SVT_BUTTON;
     hits[hit_n].label=feather_lay.action; hit_n++;
     for(int i=0;i<feather_lay.tab_count;i++){
       hits[hit_n].frame=feather_lay.tabs[i].frame;
       hits[hit_n].kind=INA_SVT_TAB_VIEW;
       hits[hit_n].label=feather_lay.tabs[i].title; hit_n++;
     }
     return hit_n;
   }
 }
 InaTLNode *root=convert(tree); if(!root) return 0;
 ina_tl_fb_fill(fb,(InaTLColor){242,242,247,255});
 ina_tl_layout(root,(InaTLRect){0,0,fb->width,fb->height});
 ina_tl_render(root,fb);
 collect(tree,root);
 return hit_n;
}
int ina_pipeline_last_node_count(void){return hit_n;}
int ina_pipeline_hit_test(double x,double y,const char **label_out){
 int best=-1; double best_area=1e18;
 for(int i=0;i<hit_n;i++){
   InaTLRect f=hits[i].frame;
   if(x>=f.x&&x<f.x+f.w&&y>=f.y&&y<f.y+f.h){
     double a=f.w*f.h; if(a<best_area){best_area=a;best=i;}
   }
 }
 if(best<0) return -1;
 if(label_out) *label_out=hits[best].label;
 return hits[best].kind;
}

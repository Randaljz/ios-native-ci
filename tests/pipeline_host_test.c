#include "../src/ina_pipeline.h"
#include <stdio.h>
#include <string.h>
int main(void){
 InaSvtNode *root=ina_svt_container(INA_SVT_VSTACK,10);
 InaSvtNode *t=ina_svt_text("Feather"); ina_svt_add_child(root,t);
 InaSvtNode *b=ina_svt_button("Open"); ina_svt_add_child(root,b);
 InaTLFramebuffer fb={0};
 if(!ina_tl_fb_create(&fb,440,956,(InaTLColor){255,255,255,255})) return 1;
 int n=ina_pipeline_render(root,&fb);
 long dark=ina_tl_fb_count_color(&fb,(InaTLColor){20,20,20,255});
 const char *label=NULL; int kind=ina_pipeline_hit_test(30,20,&label);
 printf("PIPELINE nodes=%d dark=%ld hit=%d label=%s checksum=%llx\n",n,dark,kind,label?label:"",(unsigned long long)ina_tl_fb_checksum(&fb));
 ina_tl_fb_free(&fb); ina_svt_free(root);
 if(n!=3||dark<=0) return 1;
 printf("PIPELINE PASS\n"); return 0;
}

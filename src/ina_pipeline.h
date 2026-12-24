/* Pipeline: SwiftUI view tree -> text/layout renderer -> touch hit-test.
   Clean-room, ours. Honest limit: tree nodes come from our model/proxy
   bridge; guest SwiftUI value layout is not read here. */
#ifndef INA_PIPELINE_H
#define INA_PIPELINE_H
#include "ina_swiftui_view_tree.h"
#include "ina_text_layout.h"
/* Layout+render tree into fb (cleared white). Returns node count rendered,
   0 on failure. Last layout frames are kept for hit-testing. */
int ina_pipeline_render(const InaSvtNode *tree, InaTLFramebuffer *fb);
/* Hit-test last rendered layout. Returns kind (InaSvtKind) or -1;
   label_out (if non-NULL) receives node label. */
int ina_pipeline_hit_test(double x, double y, const char **label_out);
int ina_pipeline_last_node_count(void);
#endif

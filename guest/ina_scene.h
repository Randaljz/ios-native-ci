/* Guest-visible Scene/WindowGroup descriptor accessors implemented by
   src/swiftui_scene.c. Written by us; no Apple headers. A Swift guest
   reaches the same registry by constructing a WindowGroup; these C
   accessors let our own guests verify what was registered. */
#ifndef INA_GUEST_SCENE_H
#define INA_GUEST_SCENE_H

#define INA_SCENE_VALUE_MAGIC 0x696e615363656e65ULL /* "inaScene" */
#define INA_SCENE_KIND_WINDOW_GROUP 1

long ina_scene_count(void);
long ina_scene_latest_kind(void);
double ina_scene_latest_width(void);
double ina_scene_latest_height(void);
void *ina_scene_latest_content_fn(void);
/* Invoke the latest descriptor's content closure (Swift closure ABI:
   context in x20, indirect result in x8) into result_buf. */
int ina_scene_invoke_latest_content(void *result_buf);

#endif

CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
all: ina-loader guest/hello guest/unknown guest/objc guest/wave2 guest/wave2b guest/wave3 guest/wave4 guest/scene guest/touch
ina-loader: src/loader.c src/runtime.c src/objc.c src/foundation.c \
            src/coregraphics.c src/dispatch.c src/corefoundation.c \
            src/swift.c src/render.c src/quartzcore.c src/coretext.c \
src/uikit.c src/network.c src/imageio.c src/security.c src/avphotos.c src/locmap.c src/dataweb.c src/metal_motion.c src/notify_bg.c src/swiftui_combine.c src/coreml_vision.c src/ar_bluetooth.c src/health_store.c src/game_pencil.c src/swift_stdlib.c src/swift_foundation.c src/swift_swiftui.c src/swift_combine_net.c src/objc_c_surface.c src/swiftui_scene.c src/runtime.h src/ina_internal.h src/ina_ui.h src/ina_scene.h src/swiftui_view_tree.c src/swiftui_view_tree_bridge.c src/ina_swiftui_view_tree.h src/ina_text_layout.c src/ina_text_layout.h src/ina_pipeline.c src/ina_pipeline.h src/ina_feather_layout.c src/ina_feather_layout.h src/ina_nav.c src/ina_nav.h src/swift_foundation_common.c src/swiftui_common.c src/catalog_c_objc.c src/catalog_c_objc_table.inc
	$(CC) $(CFLAGS) -pthread -o $@ src/loader.c src/runtime.c src/objc.c \
	    src/foundation.c src/coregraphics.c src/dispatch.c \
	    src/corefoundation.c src/swift.c src/render.c src/quartzcore.c \
	    src/coretext.c src/uikit.c src/network.c src/imageio.c \
src/security.c src/avphotos.c src/locmap.c src/dataweb.c src/metal_motion.c src/notify_bg.c src/swiftui_combine.c src/coreml_vision.c src/ar_bluetooth.c src/health_store.c src/game_pencil.c src/swift_stdlib.c src/swift_foundation.c src/swift_swiftui.c src/swift_combine_net.c src/objc_c_surface.c src/swiftui_scene.c src/swiftui_view_tree.c src/swiftui_view_tree_bridge.c src/ina_text_layout.c src/ina_pipeline.c src/ina_feather_layout.c src/touch.c src/touch_classes.c src/ina_nav.c src/ina_touch.h src/ina_nav.h src/swift_foundation_common.c src/swiftui_common.c src/catalog_c_objc.c -lm -ldl -rdynamic
guest/hello: guest/hello.c scripts/build-guest.sh
	./scripts/build-guest.sh guest/hello.c guest/hello
guest/unknown: guest/unknown.c scripts/build-guest.sh
	./scripts/build-guest.sh guest/unknown.c guest/unknown
guest/objc: guest/objc.m guest/ina_foundation.h scripts/build-guest.sh
	./scripts/build-guest.sh guest/objc.m guest/objc
guest/wave2: guest/wave2.m guest/ina_foundation.h guest/ina_dispatch.h \
             guest/ina_uikit.h scripts/build-guest.sh
	./scripts/build-guest.sh guest/wave2.m guest/wave2
guest/wave2b: guest/wave2b.m guest/ina_foundation.h guest/ina_dispatch.h \
             guest/ina_uikit.h guest/ina_network.h guest/ina_imageio.h \
             scripts/build-guest.sh
	./scripts/build-guest.sh guest/wave2b.m guest/wave2b guest/wave3
build/test_text_layout: src/ina_text_layout.c src/ina_text_layout.h tests/test_text_layout.c
	mkdir -p build
	$(CC) $(CFLAGS) -std=c11 -Werror -o $@ src/ina_text_layout.c tests/test_text_layout.c -lm
test-text-layout: build/test_text_layout
	./build/test_text_layout build/sample-440x956.png
build/feather_layout_test: src/ina_feather_layout.c src/ina_feather_layout.h src/ina_text_layout.c src/ina_text_layout.h tests/feather_layout_test.c
	mkdir -p build
	$(CC) $(CFLAGS) -std=c11 -Werror -o $@ tests/feather_layout_test.c src/ina_feather_layout.c src/ina_text_layout.c -lm
test-feather-layout: build/feather_layout_test
	./build/feather_layout_test build/feather-440x956.png
build/nav_touch_state_test: src/ina_nav.c src/ina_nav.h src/touch.c src/ina_text_layout.c tests/nav_touch_state_test.c
	mkdir -p build
	$(CC) $(CFLAGS) -Werror -I src -o $@ tests/nav_touch_state_test.c src/ina_nav.c src/touch.c src/ina_text_layout.c -lm
test-nav: build/nav_touch_state_test
	./build/nav_touch_state_test
test: all test-text-layout test-feather-layout test-nav
	sh ./tests/run.sh
clean:
	rm -f ina-loader guest/hello guest/hello.o guest/unknown guest/unknown.o \
guest/objc guest/objc.o guest/wave2 guest/wave2.o guest/wave2b guest/wave2b.o guest/wave3 guest/wave3.o guest/wave4 guest/wave4.o guest/scene guest/scene.o guest/touch guest/touch.o \
	      frame.png frame-after.png
.PHONY: all test clean
guest/wave3: guest/wave3.m guest/ina_foundation.h guest/ina_uikit.h guest/ina_avphotos.h guest/ina_locmap.h guest/ina_dataweb.h guest/ina_metal_motion.h guest/ina_notify_bg.h scripts/build-guest.sh
	./scripts/build-guest.sh guest/wave3.m guest/wave3

guest/wave4: guest/wave4.m guest/ina_foundation.h guest/ina_uikit.h guest/ina_swiftui_combine.h guest/ina_coreml_vision.h guest/ina_ar_bluetooth.h guest/ina_health_store.h guest/ina_game_pencil.h scripts/build-guest.sh
	./scripts/build-guest.sh guest/wave4.m guest/wave4

guest/scene: guest/scene.c guest/ina_scene.h scripts/build-guest.sh
	./scripts/build-guest.sh guest/scene.c guest/scene

# Uji manual link IPA: make ipa-test URL=https://…/App.ipa
ipa-test: ina-loader
	python3 scripts/ipa-test.py "$(URL)"
.PHONY: ipa-test

guest/touch: guest/touch.m guest/ina_uikit.h scripts/build-guest.sh
	./scripts/build-guest.sh guest/touch.m guest/touch

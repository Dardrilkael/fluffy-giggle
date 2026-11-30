# Configurable dense feed-forward networks, backpropagation and inference.
# Public headers expose only std + ws::core; the runtime-sized matrix machinery
# stays behind the private ws::math link.
ws_add_library(ai_gen DEPENDS ws::core)
target_link_libraries(ws_ai_gen PRIVATE ws::math)

ws_add_test(ai_gen SOURCES tests/test_ai_gen.cpp tests/test_training_session.cpp
                         tests/test_multimodal.cpp)
target_link_libraries(test_ai_gen PRIVATE ws::math)

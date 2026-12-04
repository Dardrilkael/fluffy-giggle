# Thin train/resume/info/predict CLI over ws::ai_gen. All neural behavior stays
# in the lib; JSON/CSV conversion and console/file output stay in this app.
ws_add_app(ai_gen_trainer DEPENDS ws::ai_gen ws::settings)

if(WS_BUILD_TESTS AND NOT ANDROID AND TARGET ai_gen_trainer)
  find_program(_python3 NAMES python3 python)
  if(_python3)
    add_test(NAME ai_gen_trainer_smoke
      COMMAND ${_python3}
              "${CMAKE_SOURCE_DIR}/tools/smoke_ai_gen_trainer.py"
              --trainer "$<TARGET_FILE:ai_gen_trainer>")
  endif()
endif()

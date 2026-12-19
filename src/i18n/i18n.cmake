list(APPEND NUSKI_I18N_SOURCES
  src/i18n/i18n.cpp)

if(TARGET nuski_i18n AND TARGET nuski_core)
  target_link_libraries(nuski_i18n PUBLIC nuski_core)
endif()

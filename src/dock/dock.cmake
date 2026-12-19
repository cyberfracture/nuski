list(APPEND NUSKI_DOCK_SOURCES
  src/dock/dock_workspace.cpp
)

# The parent creates the optional target after it includes the source fragments.
cmake_language(DEFER CALL target_link_libraries nuski_dock PUBLIC nuski_ui nuski_window)

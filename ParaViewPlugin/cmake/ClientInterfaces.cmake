# Auto-start, dock windows, and context menus for VESPAPlugin.
# Accumulates vespa_plugin_qt_auto_interfaces / vespa_plugin_qt_auto_sources
# and shyx_ai_assistant_interfaces / shyx_ai_assistant_sources.

set(vespa_plugin_qt_auto_interfaces)
set(vespa_plugin_qt_auto_sources)
set(shyx_ai_assistant_interfaces)
set(shyx_ai_assistant_sources)

if (NOT PARAVIEW_USE_QT)
  return()
endif()

paraview_plugin_add_auto_start(
  CLASS_NAME "pqPulseGlyphAnimationManager"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES pulse_glyph_autostart_interfaces
  SOURCES pulse_glyph_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${pulse_glyph_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${pulse_glyph_autostart_sources}
  Representations/pqPulseGlyphAnimationManager.cxx
  Representations/pqPulseGlyphAnimationManager.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqAnimatedStreamlineAnimationManager"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES animated_streamline_autostart_interfaces
  SOURCES animated_streamline_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${animated_streamline_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${animated_streamline_autostart_sources}
  Representations/pqAnimatedStreamlineAnimationManager.cxx
  Representations/pqAnimatedStreamlineAnimationManager.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqHologramAnimationManager"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES hologram_autostart_interfaces
  SOURCES hologram_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${hologram_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${hologram_autostart_sources}
  Representations/pqHologramAnimationManager.cxx
  Representations/pqHologramAnimationManager.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXSphereSelectionAutoStart"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES sphere_selection_autostart_interfaces
  SOURCES sphere_selection_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${sphere_selection_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${sphere_selection_autostart_sources}
  selection/SphereSelection/pqSHYXSphereSelectionAutoStart.cxx
  selection/SphereSelection/pqSHYXSphereSelectionAutoStart.h
  selection/SphereSelection/pqSHYXSphereSelectionViewFrameActions.cxx
  selection/SphereSelection/pqSHYXSphereSelectionViewFrameActions.h
  selection/SphereSelection/pqSHYXSphereSelectionController.cxx
  selection/SphereSelection/pqSHYXSphereSelectionController.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXPolygonSelectionAutoStart"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES polygon_selection_autostart_interfaces
  SOURCES polygon_selection_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${polygon_selection_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${polygon_selection_autostart_sources}
  selection/PolygonSelection/pqSHYXPolygonSelectionAutoStart.cxx
  selection/PolygonSelection/pqSHYXPolygonSelectionAutoStart.h
  selection/PolygonSelection/pqSHYXPolygonSelectionViewFrameActions.cxx
  selection/PolygonSelection/pqSHYXPolygonSelectionViewFrameActions.h
  selection/PolygonSelection/pqSHYXPolygonSelectionController.cxx
  selection/PolygonSelection/pqSHYXPolygonSelectionController.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXGrowSelectionWithSimilarAutoStart"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES grow_selection_similar_autostart_interfaces
  SOURCES grow_selection_similar_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${grow_selection_similar_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${grow_selection_similar_autostart_sources}
  selection/GrowSelectionWithSimilar/pqSHYXGrowSelectionWithSimilarAutoStart.cxx
  selection/GrowSelectionWithSimilar/pqSHYXGrowSelectionWithSimilarAutoStart.h
  selection/GrowSelectionWithSimilar/pqSHYXGrowSelectionWithSimilarViewFrameActions.cxx
  selection/GrowSelectionWithSimilar/pqSHYXGrowSelectionWithSimilarViewFrameActions.h
  selection/GrowSelectionWithSimilar/pqSHYXGrowSelectionWithSimilarController.cxx
  selection/GrowSelectionWithSimilar/pqSHYXGrowSelectionWithSimilarController.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXProximityGapSelectionAutoStart"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES proximity_gap_selection_autostart_interfaces
  SOURCES proximity_gap_selection_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${proximity_gap_selection_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${proximity_gap_selection_autostart_sources}
  selection/ProximityGapSelection/pqSHYXProximityGapSelectionAutoStart.cxx
  selection/ProximityGapSelection/pqSHYXProximityGapSelectionAutoStart.h
  selection/ProximityGapSelection/pqSHYXProximityGapSelectionViewFrameActions.cxx
  selection/ProximityGapSelection/pqSHYXProximityGapSelectionViewFrameActions.h
  selection/ProximityGapSelection/pqSHYXProximityGapSelectionController.cxx
  selection/ProximityGapSelection/pqSHYXProximityGapSelectionController.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXDeleteSelectionShortcut"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES delete_selection_shortcut_interfaces
  SOURCES delete_selection_shortcut_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${delete_selection_shortcut_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${delete_selection_shortcut_sources}
  selection/DeleteSelectionShortcut/pqSHYXDeleteSelectionShortcut.cxx
  selection/DeleteSelectionShortcut/pqSHYXDeleteSelectionShortcut.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXQuickFilterWheel"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES quick_filter_wheel_interfaces
  SOURCES quick_filter_wheel_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${quick_filter_wheel_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${quick_filter_wheel_sources}
  selection/QuickFilterWheel/pqSHYXQuickFilterWheel.cxx
  selection/QuickFilterWheel/pqSHYXQuickFilterWheel.h
  selection/QuickFilterWheel/pqSHYXQuickFilterWheelConfigDialog.cxx
  selection/QuickFilterWheel/pqSHYXQuickFilterWheelConfigDialog.h
  selection/QuickFilterWheel/pqSHYXQuickFilterWheelOverlay.cxx
  selection/QuickFilterWheel/pqSHYXQuickFilterWheelOverlay.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXRecoveryAutoStart"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES recovery_autostart_interfaces
  SOURCES recovery_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${recovery_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${recovery_autostart_sources}
  Recovery/pqSHYXRecoveryAutoStart.cxx
  Recovery/pqSHYXRecoveryAutoStart.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXCheckpointAutoStart"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES checkpoint_autostart_interfaces
  SOURCES checkpoint_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${checkpoint_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${checkpoint_autostart_sources}
  Recovery/pqSHYXCheckpointAutoStart.cxx
  Recovery/pqSHYXAtomicFile.h
  Recovery/pqSHYXCheckpointStore.h
  Recovery/pqSHYXCheckpointAutoStart.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXVascularCategoryAutoStart"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES vascular_category_autostart_interfaces
  SOURCES vascular_category_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${vascular_category_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${vascular_category_autostart_sources}
  VascularCategory/pqSHYXVascularCategoryAutoStart.cxx
  VascularCategory/pqSHYXVascularCategoryAutoStart.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXSkeletonExtractionAutoStart"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES skeleton_extraction_autostart_interfaces
  SOURCES skeleton_extraction_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${skeleton_extraction_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${skeleton_extraction_autostart_sources}
  SkeletonExtraction/pqSHYXSkeletonExtractionAutoStart.cxx
  SkeletonExtraction/pqSHYXSkeletonExtractionAutoStart.h)

paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXAIAssistantAutoStart"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES shyx_ai_autostart_interfaces
  SOURCES shyx_ai_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${shyx_ai_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${shyx_ai_autostart_sources}
  AIAssistant/pqSHYXAIAssistantAutoStart.cxx
  AIAssistant/pqSHYXAIAssistantAutoStart.h)

list(APPEND vespa_plugin_qt_auto_interfaces pqSHYXSelectBlockContextMenu)
list(APPEND vespa_plugin_qt_auto_sources
  selection/SelectBlock/pqSHYXSelectBlockContextMenu.cxx
  selection/SelectBlock/pqSHYXSelectBlockContextMenu.h)

list(APPEND vespa_plugin_qt_auto_interfaces pqSHYXSelectSimilarContextMenu)
list(APPEND vespa_plugin_qt_auto_sources
  selection/SelectSimilar/pqSHYXSelectSimilarContextMenu.cxx
  selection/SelectSimilar/pqSHYXSelectSimilarContextMenu.h)

list(APPEND vespa_plugin_qt_auto_interfaces pqSHYXPickCenterContextMenu)
list(APPEND vespa_plugin_qt_auto_sources
  selection/PickCenter/pqSHYXPickCenterContextMenu.cxx
  selection/PickCenter/pqSHYXPickCenterContextMenu.h
  widgets/pqSHYXStatusNotifier.cxx
  widgets/pqSHYXStatusNotifier.h)

paraview_plugin_add_dock_window(
  CLASS_NAME pqSHYXAIAssistantPanel
  DOCK_AREA Right
  INTERFACES shyx_ai_assistant_interfaces
  SOURCES shyx_ai_assistant_sources)
list(APPEND shyx_ai_assistant_sources
  AIAssistant/pqSHYXAIAssistantPanel.cxx
  AIAssistant/pqSHYXAIAssistantPanel.h
  AIAssistant/pqSHYXCurlRequest.cxx
  AIAssistant/pqSHYXCurlRequest.h
  AIAssistant/pqSHYXAIChatView.cxx
  AIAssistant/pqSHYXAIChatView.h
  AIAssistant/pqSHYXAIImageAnnotator.cxx
  AIAssistant/pqSHYXAIImageAnnotator.h
  AIAssistant/pqSHYXAIAgentTools.cxx
  AIAssistant/pqSHYXProxyNames.h
  AIAssistant/pqSHYXAIAgentTools.h
  AIAssistant/pqSHYXAIWebTools.cxx
  AIAssistant/pqSHYXAIWebTools.h
  AIAssistant/pqSHYXAIMcpServer.cxx
  AIAssistant/pqSHYXAIMcpServer.h
  AIAssistant/pqSHYXAIMemory.cxx
  AIAssistant/pqSHYXAIMemory.h
  AIAssistant/pqSHYXPythonSyntaxHighlighter.cxx
  AIAssistant/pqSHYXPythonSyntaxHighlighter.h
  AIAssistant/pqSHYXAIOutputLog.cxx
  AIAssistant/pqSHYXAIOutputLog.h)

# RenderView title-bar button: save the state and render the time series with
# several headless pvpython workers (scripts/render_state_frames.py, bundled as
# a Qt resource).
paraview_plugin_add_auto_start(
  CLASS_NAME "pqSHYXRenderFramesAutoStart"
  STARTUP onStartup
  SHUTDOWN onShutdown
  INTERFACES render_frames_autostart_interfaces
  SOURCES render_frames_autostart_sources)
list(APPEND vespa_plugin_qt_auto_interfaces ${render_frames_autostart_interfaces})
list(APPEND vespa_plugin_qt_auto_sources
  ${render_frames_autostart_sources}
  RenderFrames/pqSHYXRenderFramesAutoStart.cxx
  RenderFrames/pqSHYXRenderFramesAutoStart.h
  RenderFrames/pqSHYXRenderFramesViewFrameActions.cxx
  RenderFrames/pqSHYXRenderFramesViewFrameActions.h)


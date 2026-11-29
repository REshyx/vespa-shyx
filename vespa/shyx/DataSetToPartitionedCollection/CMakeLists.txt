set(classes
  vtkSHYXDataSetToPartitionedCollection)
vtk_module_add_module(vtkSHYXDataSetToPartitionedCollection
  FORCE_STATIC
  CLASSES ${classes}
)

if(MSVC)
  target_compile_options(vtkSHYXDataSetToPartitionedCollection PRIVATE /utf-8)
endif()

if(NOT TARGET TBB::tbb)
  find_package(TBB QUIET)
endif()
if(TARGET TBB::tbb)
  target_compile_definitions(vtkSHYXDataSetToPartitionedCollection
    PRIVATE VTKSHYXDATASETTOPARTITIONEDCOLLECTION_HAVE_TBB)
  vtk_module_link(vtkSHYXDataSetToPartitionedCollection PRIVATE TBB::tbb)
endif()

vespa_plugin_xml(SHYXDataSetToPartitionedCollection.xml)

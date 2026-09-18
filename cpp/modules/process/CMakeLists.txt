oo_add_module(process)

if(WIN32)
    target_link_libraries(openocean_process PRIVATE ws2_32)
    target_link_libraries(openocean_core PRIVATE ws2_32)
endif()

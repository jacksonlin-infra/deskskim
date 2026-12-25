add_library(deskskim-discovery STATIC
  protocol.cpp protocol.h networks.cpp networks.h finder.cpp finder.h responder.cpp responder.h
  recovery.cpp recovery.h controller_address.h
)
target_link_libraries(deskskim-discovery PUBLIC common Qt6::Core Qt6::Network)

# The core answers, the window asks.
target_link_libraries(app PUBLIC deskskim-discovery)
target_link_libraries(gui PUBLIC deskskim-discovery)

set(SOURCES
        main.cpp
        CST820.cpp
    )
idf_component_register(SRCS ${SOURCES}
                    INCLUDE_DIRS .
                    REQUIRES joltwallet__littlefs
                    )

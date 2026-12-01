/* Release version of the node software (semantic versioning, see README "Versioning"); keep library.json in step. */
#ifndef LMESH_VERSION_H
#define LMESH_VERSION_H

#define LMESH_VERSION_MAJOR 1
#define LMESH_VERSION_MINOR 1
#define LMESH_VERSION_PATCH 0

#define LMESH_VERSION_STR_(x) #x
#define LMESH_VERSION_STR(x) LMESH_VERSION_STR_(x)
#define LMESH_VERSION                                                                                                  \
    LMESH_VERSION_STR(LMESH_VERSION_MAJOR) "." LMESH_VERSION_STR(LMESH_VERSION_MINOR) "." LMESH_VERSION_STR(          \
        LMESH_VERSION_PATCH)

#endif

/* The SDK's Python interface header includes boost/python/object.hpp for a few
 * templates that the host never uses. These declarations are all it needs, so
 * neither Boost nor the Python headers are required to build the host. */
#pragma once

struct _object;
typedef struct _object PyObject;

namespace boost { namespace python { class object; } }

/* niflib is built without its qhull part (see tools/get_deps.sh). One collision
 * class still asks for it; the game's models are drawn without collision data. */
#include <vector>
#include <nif_math.h>

namespace Niflib { namespace NifQHull {
std::vector<Vector3> compute_convex_hull(const std::vector<Vector3>& points) { return points; }
}}

/* Cv4FAStarIFaceImpl.h - the pathfinder interface the game DLL calls.
 *
 * In the original the pathfinder lives in the EXE. The DLL uses it for unit paths,
 * trade routes and city plots, and also as a flood fill that gives every plot of a
 * land mass the same area number. Without it each plot is an area of its own, and
 * map scripts, the AI and trade go wrong without any error.
 */
#ifndef CV4_MODHOST_FASTAR_IMPL_H
#define CV4_MODHOST_FASTAR_IMPL_H

class CvDLLFAStarIFaceBase;

/* One object for the life of the process. */
CvDLLFAStarIFaceBase* cv4_create_fastar_iface();

/* Searches so far, for the log. */
unsigned cv4_fastar_path_count();

#endif

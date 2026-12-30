/* globe_fs.sh - see globe.sh: drops what lies across the line where the world's copy ends.
 * On the flat world v_seam is (0, 1) and nothing is dropped. */
#define GLOBE_SEAM() if (cos(6.2831853 * v_seam.x) - v_seam.y > 0.02) discard

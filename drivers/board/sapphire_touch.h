/* N7 FocalTech coordinates from the saved Sapphire DTB. No transport or power control.
 * Convert an already decoded point into the /dev/darwin-touch absolute axis range. */
#ifndef DARWIN_SAPPHIRE_TOUCH_H
#define DARWIN_SAPPHIRE_TOUCH_H
static inline int
sapphire_touch_point(unsigned finger, unsigned raw_x, unsigned raw_y, unsigned *x, unsigned *y)
{
	if (finger >= 10 || raw_x > 17279 || raw_y > 38399 || !x || !y) return 0;
	*x = (raw_x * 65535u + 8639) / 17279;
	*y = (raw_y * 65535u + 19199) / 38399;
	return 1;
}
#endif

/* glReadPixels(GL_RGBA, GL_UNSIGNED_BYTE), little endian, bottom row first. */
#ifndef SAPPHIRE_RGBA_H
#define SAPPHIRE_RGBA_H
static inline unsigned reference_pixel(unsigned i)
{
    const unsigned rgba[4]={0xff0000ff,0xff00ff00,0xffff0000,0xffffffff};
    return rgba[((i>>3)&1)|((i>>6)&2)];
}
static inline unsigned count_pixels(const unsigned *image)
{
    unsigned good=0;
    for (unsigned i=0;i<256;i++) good+=image[i]==reference_pixel(i);
    return good;
}
#endif

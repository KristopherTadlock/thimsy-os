/* Thimsy: generates NanoBitmapFont.h (see its header comment). Prints one line per code point
 * U+0020-U+00FF: the code, then 16 rows x 8 coverage bytes. Usage: gen_bitmap_font FONT PIXELS BASELINE */
#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdio.h>
#include <stdlib.h>
int main(int argc,char**argv){
  FT_Library lib; FT_Face face;
  if(FT_Init_FreeType(&lib)) return 1;
  if(FT_New_Face(lib,argv[1],0,&face)) {fprintf(stderr,"face\n");return 1;}
  int ph=atoi(argv[2]); int base=atoi(argv[3]);
  FT_Set_Pixel_Sizes(face,0,ph);
  for(int c=32;c<256;c++){
    unsigned char a[16][8]={{0}};
    if(!FT_Load_Char(face,c,FT_LOAD_RENDER|FT_LOAD_TARGET_LIGHT)){
      FT_GlyphSlot g=face->glyph; FT_Bitmap*b=&g->bitmap;
      int ox=g->bitmap_left + (8 - (int)(g->advance.x>>6))/2; int oy=base - g->bitmap_top;
      for(unsigned y=0;y<b->rows;y++) for(unsigned x=0;x<b->width;x++){
        int on=b->buffer[y*b->pitch + x]; int px=ox+x, py=oy+y;
        if(on&&px>=0&&px<8&&py>=0&&py<16) { int v=a[py][px]+on; a[py][px]=v>255?255:v; } }
      if(c==32) fprintf(stderr,"adv=%ld\n",g->advance.x>>6);
    }
    printf("%d",c); for(int i=0;i<16;i++) for(int j=0;j<8;j++) printf(" %02x",a[i][j]); printf("\n");
  }
  return 0;}

/*
  Victor Luchits, Samuel Villarreal and Fabien Sanglard

  The MIT License (MIT)

  Copyright (c) 2021 Victor Luchits, Derek John Evans, id Software and ZeniMax Media

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
*/

#include "doomdef.h"
#include "mars.h"


void Mars_Sec_M_AnimateFire(void)
{
}

/* 
================ 
= 
= I_InitMenuFire  
=
================ 
*/ 
void I_InitMenuFire(jagobj_t *titlepic)
{
	const byte* doompalette;

	Mars_SetVDPPri(1);

	doompalette = W_POINTLUMPNUM(W_GetNumForName("PLAYPALS"));

	I_SetPalette(doompalette);

	int i;
	int titlepic_pos_x = 0;

	if (!titlepic)
		return;

	titlepic_pos_x = (320 - BIGSHORT(titlepic->width)) / 2;

	for (i = 0; i < 2; i++)
	{
		DrawFillRect(0, 0, 320, 224, 0);

		DrawJagobj2(titlepic, titlepic_pos_x, 0, 0, 0, 0, 0, I_FrameBuffer());

		UpdateBuffer();
	}
}

/*
================
=
= I_StopMenuFire
=
================
*/
void I_StopMenuFire(void)
{
}

/*
================
=
= I_DrawMenuFire
=
================
*/
void I_DrawMenuFire(void)
{
}

/*
  CALICO

  String utilites, formatted printing

  The MIT License (MIT)

  Copyright (c) 2016 James Haley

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

#include <stdio.h>
#include "doomdef.h"


/* formatted output: at most nmax bytes with the terminating 0 (the rest is
   dropped). Returns the whole output's length, or -1 for an unknown
   conversion. %c %s %o %x %X %p %P %i %d %u, with width and 0 pad; 'l' is
   ignored (long is int) */
int D_vsnprintf(char* string, size_t nmax, const char* format, va_list argptr)
{
    size_t n = 0;
    int len, div, fieldsize, known = 1;
    unsigned long num;
    long snum;
    char padchar, digits[12];
    const char* str;

#define PUT(c) do { const char c_ = (c); if (n + 1 < nmax) string[n] = c_; n++; } while (0)

    for (; *format; format++)
    {
        if (*format != '%')
        {
            PUT(*format);
            continue;
        }
        format++;

        /* set field pad character to 0 if necessary */
        padchar = ' ';
        if (*format == '0')
        {
            padchar = '0';
            format++;
        }

        /* get the fieldwidth if any */
        fieldsize = 0;
        while (*format >= '0' && *format <= '9')
            fieldsize = fieldsize * 10 + *(format++) - '0';

        /* get rid of 'l' if present */
        if (*format == 'l')
            format++;

        if (*format == 'c')
        {
            PUT(va_arg(argptr, int));
            continue;
        }
        if (*format == 's')
        {
            str = va_arg(argptr, const char*);
            for (len = mystrlen(str); fieldsize > len; fieldsize--)
                PUT(padchar); /* do field pad */
            while (*str)
                PUT(*str++); /* copy string */
            continue;
        }

        if (*format == 'o') /* octal */
        {
            div = 8;
            num = va_arg(argptr, int);
        }
        else if (*format == 'x' || *format == 'X' || *format == 'p' || *format == 'P') /* hex */
        {
            div = 16;
            num = va_arg(argptr, int);
        }
        else if (*format == 'i' || *format == 'd' || *format == 'u') /* decimal */
        {
            div = 10;
            snum = va_arg(argptr, int);
            if (snum < 0 && *format != 'u') /* handle negative %i or %d */
            {
                PUT('-');
                num = -(unsigned long)snum;
                if (fieldsize) fieldsize--;
            }
            else num = snum;
        }
        else
        {
            known = 0; /* unrecognized format specifier */
            break;
        }

        /* print any decimal or hex integer: its digits, lowest first, then
           the pad and the digits out */
        len = 0;
        do
        {
            int d = num % div;
            digits[len++] = d > 9 ? d - 10 + 'A' : d + '0';
            num /= div;
        } while (num);
        for (; fieldsize > len; fieldsize--)
            PUT(padchar); /* pad out */
        while (len)
            PUT(digits[--len]);
    }
#undef PUT

    if (nmax)
        string[n < nmax ? n : nmax - 1] = 0;
    return known ? (int)n : -1;
}

// EOF


#tryinclude <gh_506/include/lib/entry>
#if defined INCLUDE_VALUE
    #error Angle brackets should only search include directories
#endif

#include "gh_506/include/lib/entry"
#include "gh_506\include\lib\entry"
#include "gh_506/include\lib/entry"
#include <lib/entry>
#include <lib\entry>

main()
{
    return INCLUDE_VALUE;
}

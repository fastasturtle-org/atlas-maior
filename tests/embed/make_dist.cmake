# Writes a small web/dist stand-in: index.html, an empty file, and a file of 200,000 bytes of
# every value from 1 to 255 and a line end, over the 64 KB that one string literal may hold.
# cmake -DOUT=<dir> -P make_dist.cmake
set(run "")
foreach(i RANGE 1 255)
  string(ASCII ${i} c)
  string(APPEND run "${c}")
endforeach()
set(big "")
foreach(i RANGE 1 785)
  string(APPEND big "${run}")
endforeach()
string(SUBSTRING "${big}" 0 200000 big)
file(MAKE_DIRECTORY "${OUT}")
file(WRITE "${OUT}/index.html" "<!doctype html><title>t</title>")
file(WRITE "${OUT}/empty.txt" "")
# Not file(WRITE): on Windows it writes "\n" as "\r\n". file(CONFIGURE) keeps the bytes and adds
# one "\n" at the end. @ONLY: the run has no @NAME@ to replace.
file(CONFIGURE OUTPUT "${OUT}/big.js" CONTENT "${big}" @ONLY NEWLINE_STYLE LF)

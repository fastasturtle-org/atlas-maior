# The launcher accepts only the reader that was built with it.
file(SHA256 "${READER}" digest)
file(WRITE "${OUTPUT}" "#pragma once\ninline constexpr char kReaderSha256[] = \"${digest}\";\n")

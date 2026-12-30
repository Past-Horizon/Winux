## Dev Guidelines

1. No .h files under src/ or .cpp files under include/
2. Use camelCase for variables and PascalCase for files, namespaces, methods, etc
3. Do not use #if def platform guards under portable code (such as under Platform/General)
4. If you have non-platform specific code that can be shared between platforms, put it under Platform/General/ (otherwise keep it under Windows/ or Linux/ paltform)
5. Do not write heavy prose in files to document something, small focused comments are okay.
6. Don't turn off clang-tidy just to pass build
7. Don't leak Winux library code into generic initialization stuff (such as Platform.cpp, you shouldn't put Windows/Linux library specific slop in there)

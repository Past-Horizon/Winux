## Basics

- Do not add .hpp/h files under the src/ directory, Winux does not follow the usual private (::detail::), or Pimpl convention.

- Use cameCase for variables
- Use hungarian annotation
- Use PascalCase for the following things:
1. filenames
2. namespaces
3. methods
4. folder names

- A folder or file should contain a maxiumum of 3 English words in it's name, more details:
1. For a folder 1 word is preferred.
2. For a file 2 words is preffered.

## Commenting Style

- Do not write heavy prose in C++ code, keep it lean. If you do need to comment something, please follow my style:
I use comments so the next time I browse a file, I don't need to parse the C++ code to understand what it does.
Basically explain what's going on, don't explain how it does it.
For example say you are handling user input, and the user may leave it empty and submit, I would comment it this way
```cpp
// we may get empty input so check it before using
```
Use comments to explain your thoughts, leave notes, etc; not to write useless prose.

## Coding Style

Conform to iditomatic C++20 style, RAII, clean and well written code. Do not clutter a file with unrelated code. Always validate stuff instead of trusting (but don't go to extremes, like say you are getting base lib and checking if its 0, that's extreme)
See Basics as well.

## Building

Please use scripts/Build.py when building Winux for either configuration.
Do not turn off clang-tidy just because it catches mistakes at build time, fix them instead.

## Dependencies

- Prefer the C++ standard library when possible.
- Do not introduce dependencies for stuff that can be implemented using existing project code.
- Avoid vendoring entire libraries for small pieces of functionality.
- Keep third-party integrations isolated.

## Other

You may also read docs/DevelopmentGuidelines.md for extra or similar info.
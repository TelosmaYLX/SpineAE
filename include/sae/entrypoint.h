#pragma once
// Keep command-line paths in the native encoding accepted by std::filesystem.
#ifdef _WIN32
#define SAE_MAIN wmain(int argc,wchar_t** argv)
#else
#define SAE_MAIN main(int argc,char** argv)
#endif

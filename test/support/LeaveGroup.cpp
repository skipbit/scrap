#include <unistd.h>

/**
 * Moves to a process group of its own, then becomes the program its arguments
 * name.
 */
int main(int argc, char* argv[])
{
    if ((argc < 2) || (::setpgid(0, 0) != 0)) {
        return 1;
    }
    ::execv(argv[1], argv + 1);
    return 1;
}

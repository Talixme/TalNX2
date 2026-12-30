// prints the color of each picture
#define ICON_TEST
#include "../icon.cpp"
#include <vector>
int main(int argc, char** argv)
{
    for (int i = 1; i < argc; i++)
    {
        std::vector<uint8_t> data(4000000);
        FILE* f = fopen(argv[i], "rb");
        data.resize(fread(data.data(), 1, data.size(), f));
        fclose(f);
        printf("%06x\n", Icon_GetColor(data.data(), data.size()));
        for (size_t cut = 0; cut < data.size(); cut += 997) // broken ones only have no color
            Icon_GetColor(data.data(), cut);
    }
}

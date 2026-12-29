#include "inject.h"
#include "install.h"
extern const u8 HelperData[] =
{
#embed <talnx2_helper.nso>
};
extern const size_t HelperSize = sizeof(HelperData);
// built with helper32/build.sh, nx2-imgui has no compiler for it
extern const u8 Helper32Data[] =
{
#embed "helper32/talnx2_helper32.nso"
};
extern const size_t Helper32Size = sizeof(Helper32Data);
extern const u8 FlowHelperData[] =
{
#embed <talnx2.nxh>
};
extern const size_t FlowHelperSize = sizeof(FlowHelperData);
extern const u8 InjectData[] =
{
#embed <talnx2_inject.bin>
};
extern const size_t InjectSize = sizeof(InjectData);

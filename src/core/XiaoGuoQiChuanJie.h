#pragma once
#include "Processing.h"
#include "XiaoGuoQiChuanJieWire.h"
namespace qianzou {
Audio xiaoGuoQiChuanJieListeningSection(const Session &, const Review &, const Track &, const Settings &, int rate = 48000,
                         double seconds = 12., double from = -1.);
var xiaoGuoQiChuanJieDefaults();
double xiaoGuoQiChuanJieTailSeconds(const var &chain);
double xiaoGuoQiChuanJieInputTrim(const Audio &, const var &);
var kuanDuDefaults(bool on);
String xiaoGuoQiChuanJieSignature(const var &chain);
var pluginCatalogue(const Settings &);
var scanVst(const File &bundle, const Settings &, bool retry = false, const char *helper = "qianzou_pluginscan");
std::vector<File> vstBundles(const var &folders);
class XiaoGuoQiChuanJieHost {
  public:
    XiaoGuoQiChuanJieHost(const var &chain, double rate, int channels, bool live = false);
    ~XiaoGuoQiChuanJieHost();
    XiaoGuoQiChuanJieHost(const XiaoGuoQiChuanJieHost &) = delete;
    void block(float *planar);
    var configure(const var &);
    var state();
    var health();
    void editor(int slot);
    void listen(const Audio &loop);
    void stop();
    int latency = 0;

  private:
    class Connection;
    std::unique_ptr<Connection> link;
    int channels;
};
struct XiaoGuoQiChuanJieResult {
    String notice;
    int latency = 0;
    double residual = silenceDb, monoLoss = 0;
};
XiaoGuoQiChuanJieResult processXiaoGuoQiChuanJie(Audio &, double rate, const var &chain, const Cancel &cancel = {});
var baoHeQiSlot();
bool hasBaoHeQi(const var& chain);
void applyBaoHeQi(Audio&, double rate, const var& slot, const Cancel & = {});
XiaoGuoQiChuanJieResult processBuiltinRack(Audio&, double rate, const var& chain, const Cancel&);
struct BaoHeTianMiDianReading {
    std::vector<double> drive, distortion, crestLoss, response;
    double proposal = 0;
    String kind, figures, warnings;
    double hitChange = 0, loudnessChange = 0, toneChange = 0, aliasDb = silenceDb;
    bool available = false;
};
BaoHeTianMiDianReading baoHeTianMiDian(const var &chain, const Audio &, double rate, const Cancel &cancel = {});
struct StereoImage {
    double correlation = 0, monoLoss = 0;
    std::vector<double> bands, x, y;
};
StereoImage stereoImage(const Audio &copy, const Audio *original, double rate);
double monoLoss(const Audio &, const Audio *original = nullptr);
void applyKuanDu(Audio &, double, const var &);
String addCopy(var &state, const Review &, const Track &, bool fx, bool stereo);
void insertCopies(Review &, const var &);
StringArray xiaoGuoQiChuanJieNames(const Settings &);
var readXiaoGuoQiChuanJie(const Settings &, String name);
bool storeXiaoGuoQiChuanJie(const Settings &, String name, const var &);
void resolveChains(var &state, const Settings &);
} // namespace qianzou

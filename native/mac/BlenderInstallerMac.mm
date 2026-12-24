// Downloads and installs Blender from the official mirror on macOS.

#include "BlenderInstallerMac.hpp"

#import <Foundation/Foundation.h>
#import <Security/Security.h>

#include <unistd.h>

using ReceiveBytes = std::function<bool(const void* data, size_t size)>;
using ReceiveResponse = std::function<bool(NSHTTPURLResponse* response)>;

// One synchronous HTTPS request with streamed content.
@interface RMOfficialDownload : NSObject <NSURLSessionDataDelegate>
@end

@implementation RMOfficialDownload {
    dispatch_semaphore_t _finished;
    ReceiveResponse _onResponse;
    ReceiveBytes _onData;
    NSError* _error;
    BOOL _rejected;
}

- (BOOL)run:(NSURLRequest*)request
     cancel:(std::atomic<bool>&)cancel
   response:(ReceiveResponse)onResponse
       data:(ReceiveBytes)onData
      error:(std::wstring&)error {
    _finished = dispatch_semaphore_create(0);
    _onResponse = std::move(onResponse);
    _onData = std::move(onData);
    NSURLSessionConfiguration* configuration =
        NSURLSessionConfiguration.ephemeralSessionConfiguration;
    configuration.timeoutIntervalForRequest = 30;
    configuration.HTTPAdditionalHeaders = @{@"User-Agent": @"RenderMesh-BlenderInstaller/2.0"};
    NSURLSession* session = [NSURLSession sessionWithConfiguration:configuration
                                                          delegate:self
                                                     delegateQueue:nil];
    NSURLSessionDataTask* task = [session dataTaskWithRequest:request];
    [task resume];
    while (dispatch_semaphore_wait(_finished, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC)))
        if (cancel.load()) [task cancel];
    [session finishTasksAndInvalidate];
    if (cancel.load()) {
        error = L"Blender 下载已取消";
        return NO;
    }
    if (_rejected) return NO;
    if (_error) {
        error = L"连接 Blender 官方镜像失败：" +
            rm::Utf8ToWide(_error.localizedDescription.UTF8String ?: "");
        return NO;
    }
    return YES;
}

// The mirror sends large files to a nearby server. That stays allowed, but
// never over plain HTTP; the SHA-256 list comes from the official host.
- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest* _Nullable))completionHandler {
    completionHandler([request.URL.scheme.lowercaseString isEqualToString:@"https"] ? request : nil);
}

- (void)URLSession:(NSURLSession*)session
              dataTask:(NSURLSessionDataTask*)task
    didReceiveResponse:(NSURLResponse*)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
    _rejected = !_onResponse(static_cast<NSHTTPURLResponse*>(response));
    completionHandler(_rejected ? NSURLSessionResponseCancel : NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession*)session
          dataTask:(NSURLSessionDataTask*)task
    didReceiveData:(NSData*)data {
    __block BOOL ok = YES;
    [data enumerateByteRangesUsingBlock:^(const void* bytes, NSRange range, BOOL* stop) {
        if (!self->_onData(bytes, range.length)) {
            ok = NO;
            *stop = YES;
        }
    }];
    if (!ok) {
        _rejected = YES;
        [task cancel];
    }
}

- (void)URLSession:(NSURLSession*)session
                    task:(NSURLSessionTask*)task
    didCompleteWithError:(NSError*)error {
    _error = error;
    dispatch_semaphore_signal(_finished);
}
@end

namespace rm {

namespace {

constexpr std::string_view kPackageSuffix = "-macos-arm64.dmg";
constexpr uint64_t kInstallReserveBytes = 3ull * 1024 * 1024 * 1024;
// Apple developer team of the Blender Foundation.
constexpr char kBlenderRequirement[] =
    "anchor apple generic and identifier \"org.blenderfoundation.blender\" and "
    "certificate leaf[subject.OU] = \"68UA947AUU\"";

NSURL* OfficialUrl(const std::wstring& text, std::wstring& error) {
    NSURL* url = [NSURL URLWithString:@(WideToUtf8(text).c_str())];
    NSString* host = url.host.lowercaseString;
    if (![url.scheme.lowercaseString isEqualToString:@"https"] ||
        (![host isEqualToString:@"mirror.blender.org"] &&
         ![host isEqualToString:@"www.blender.org"])) {
        error = L"Blender 下载器只接受 HTTPS 官方地址";
        return nil;
    }
    return url;
}

bool DownloadText(const std::wstring& address, std::atomic<bool>& cancel, std::string& text,
                  std::wstring& error) {
    @autoreleasepool {
        NSURL* url = OfficialUrl(address, error);
        if (!url) return false;
        text.clear();
        return [[RMOfficialDownload new] run:[NSURLRequest requestWithURL:url]
            cancel:cancel
            response:[&](NSHTTPURLResponse* response) {
                if (response.statusCode == 200) return true;
                error = L"Blender 官方目录返回 HTTP " + std::to_wstring(response.statusCode);
                return false;
            }
            data:[&](const void* data, size_t size) {
                if (text.size() + size > 8 * 1024 * 1024) {
                    error = L"Blender 官方目录响应异常大";
                    return false;
                }
                text.append(static_cast<const char*>(data), size);
                return true;
            }
            error:error];
    }
}

bool DownloadPackage(const BlenderCatalogEntry& release, const fs::path& destination,
                     std::atomic<bool>& cancel, const InstallProgress& progress,
                     std::wstring& error) {
    progress(0.01, L"正在读取 Blender 官方 SHA-256 清单");
    std::string checksums;
    if (!DownloadText(release.sha256Url, cancel, checksums, error)) return false;
    const std::string expected = FindChecksum(checksums, destination.filename().string());
    if (expected.empty()) {
        error = L"Blender 官方 SHA-256 清单中没有所选版本";
        return false;
    }
    std::error_code ignored;
    fs::create_directories(destination.parent_path(), ignored);
    if (fs::is_regular_file(destination, ignored) && Sha256File(destination, &cancel) == expected)
        return true;
    const fs::path partial = destination.string() + ".partial";
    @autoreleasepool {
        NSURL* url = OfficialUrl(release.packageUrl, error);
        if (!url) return false;
        uint64_t existing = fs::is_regular_file(partial, ignored) ? fs::file_size(partial, ignored) : 0;
        NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url];
        if (existing)
            [request setValue:[NSString stringWithFormat:@"bytes=%llu-", existing]
                forHTTPHeaderField:@"Range"];
        File file = File::OpenWrite(partial);
        if (!file) {
            error = L"无法创建 Blender 下载文件：" + LastErrorMessage();
            return false;
        }
        uint64_t received = existing, total = 0;
        bool alreadyComplete = false;
        const bool ok = [[RMOfficialDownload new] run:request cancel:cancel
            response:[&](NSHTTPURLResponse* response) {
                if (response.statusCode == 416 && existing) {
                    // The partial file already has the full size.
                    alreadyComplete = true;
                    return false;
                }
                if (response.statusCode != 200 && response.statusCode != 206) {
                    error = L"Blender 官方安装包返回 HTTP " +
                        std::to_wstring(response.statusCode);
                    return false;
                }
                if (response.statusCode == 200) {
                    received = 0;
                    if (ftruncate(file.Handle(), 0) != 0) return false;
                }
                total = received + static_cast<uint64_t>(std::max<int64_t>(
                    0, response.expectedContentLength));
                return file.Seek(received);
            }
            data:[&](const void* data, size_t size) {
                if (!file.Write(data, size)) {
                    error = L"无法写入 Blender 安装包：" + LastErrorMessage();
                    return false;
                }
                received += size;
                if (total)
                    progress(0.02 + 0.68 * static_cast<double>(received) /
                                 static_cast<double>(total),
                             L"正在下载 Blender " + Utf8ToWide(release.version) + L" · " +
                                 std::to_wstring(received >> 20) + L" / " +
                                 std::to_wstring(total >> 20) + L" MB");
                return true;
            }
            error:error];
        if (!ok && !alreadyComplete) {
            if (error.empty()) error = L"Blender 下载中断，已保留断点供下次继续";
            return false;
        }
    }
    progress(0.72, L"正在校验 Blender 官方安装包的 SHA-256");
    if (Sha256File(partial, &cancel) != expected) {
        if (cancel.load()) {
            error = L"Blender 下载已取消";
        } else {
            RemoveFile(partial);
            error = L"Blender 安装包 SHA-256 校验失败，已删除损坏文件";
        }
        return false;
    }
    if (!MovePath(partial, destination, MoveMode::ReplaceDurable)) {
        error = L"无法发布已校验的 Blender 安装包：" + LastErrorMessage();
        return false;
    }
    return true;
}

bool SignedByBlenderFoundation(const fs::path& application) {
    NSURL* url = [NSURL fileURLWithPath:@(application.c_str())];
    SecStaticCodeRef code = nullptr;
    SecRequirementRef requirement = nullptr;
    const bool ok =
        SecStaticCodeCreateWithPath((__bridge CFURLRef)url, kSecCSDefaultFlags, &code) ==
            errSecSuccess &&
        SecRequirementCreateWithString((__bridge CFStringRef)@(kBlenderRequirement),
                                       kSecCSDefaultFlags, &requirement) == errSecSuccess &&
        SecStaticCodeCheckValidity(code, kSecCSCheckAllArchitectures | kSecCSStrictValidate,
                                   requirement) == errSecSuccess;
    if (requirement) CFRelease(requirement);
    if (code) CFRelease(code);
    return ok;
}

std::string BundleVersion(const fs::path& application) {
    NSDictionary* information = [NSDictionary dictionaryWithContentsOfURL:[NSURL
        fileURLWithPath:@((application / "Contents" / "Info.plist").c_str())] error:nil];
    NSString* version = information[@"CFBundleShortVersionString"];
    return version.UTF8String ?: "";
}

// "Blender.app" when the name is free, otherwise "Blender 5.2.app".
fs::path InstallDestination(const BlenderCatalogEntry& release, const fs::path& applications) {
    const fs::path standard = applications / "Blender.app";
    if (!QueryPathAttributes(standard).exists ||
        BundleVersion(standard).starts_with(release.branch + "."))
        return standard;
    return applications / ("Blender " + release.branch + ".app");
}

class MountedImage {
public:
    MountedImage(const fs::path& image, const fs::path& work, std::atomic<bool>& cancel,
                 std::wstring& error)
        : point_(work / ("mount-" + NewRandomHex(4))), log_(work / "mount.log") {
        std::error_code ignored;
        fs::create_directories(point_, ignored);
        const ProcessResult attached = RunProcess(
            "/usr/bin/hdiutil", {L"attach", L"-nobrowse", L"-readonly", L"-noautoopen",
                                 L"-mountpoint", point_.wstring(), image.wstring()},
            log_, &cancel);
        mounted_ = attached.started && attached.exitCode == 0;
        if (!mounted_) error = L"无法打开 Blender 磁盘映像。日志：" + log_.wstring();
    }
    ~MountedImage() {
        std::error_code ignored;
        if (mounted_)
            for (int attempt = 0; attempt < 5; ++attempt) {
                if (RunProcess("/usr/bin/hdiutil", {L"detach", point_.wstring()}, log_)
                        .exitCode == 0)
                    break;
                SleepMilliseconds(500);
            }
        fs::remove(point_, ignored);
    }
    explicit operator bool() const { return mounted_; }
    const fs::path& Path() const { return point_; }

private:
    fs::path point_;
    fs::path log_;
    bool mounted_ = false;
};

}  // namespace

bool FetchMacBlenderCatalog(std::vector<BlenderCatalogEntry>& releases, std::atomic<bool>& cancel,
                            std::wstring& error) {
    if (!ReadBlenderCatalog(kPackageSuffix,
            [&](const std::wstring& url, std::string& text, std::wstring& downloadError) {
                return DownloadText(url, cancel, text, downloadError);
            }, cancel, releases, error))
        return false;
    if (releases.empty()) error = L"Blender 官方镜像当前没有可用的 Apple 芯片版本";
    return !releases.empty();
}

fs::path DefaultApplicationsDirectory() {
    if (access("/Applications", W_OK) == 0) return "/Applications";
    return fs::path(NSHomeDirectory().fileSystemRepresentation) / "Applications";
}

fs::path InstallMacBlender(const BlenderCatalogEntry& release, const fs::path& cacheDirectory,
                           const fs::path& applications, std::atomic<bool>& cancel,
                           const InstallProgress& progress, std::wstring& error) {
    error.clear();
    std::error_code directoryError;
    fs::create_directories(cacheDirectory, directoryError);
    fs::create_directories(applications, directoryError);
    if (FreeDiskBytes(cacheDirectory).value_or(0) < kInstallReserveBytes ||
        FreeDiskBytes(applications).value_or(0) < kInstallReserveBytes) {
        error = L"下载并安装 Blender 至少需要 3 GB 可用空间";
        return {};
    }
    const fs::path package =
        cacheDirectory / ("blender-" + release.version + std::string(kPackageSuffix));
    if (!DownloadPackage(release, package, cancel, progress, error)) return {};

    const fs::path destination = InstallDestination(release, applications);
    const fs::path staging =
        applications / (".RenderMesh-Blender-" + NewRandomHex(4) + ".app");
    auto fail = [&](std::wstring message) {
        std::error_code ignored;
        fs::remove_all(staging, ignored);
        error = cancel.load() ? L"Blender 安装已取消" : std::move(message);
        return fs::path{};
    };
    {
        progress(0.78, L"正在打开磁盘映像");
        MountedImage image(package, cacheDirectory, cancel, error);
        if (!image) return fail(error);
        progress(0.8, L"正在复制 Blender");
        const ProcessResult copied = RunProcess(
            "/usr/bin/ditto", {(image.Path() / "Blender.app").wstring(), staging.wstring()},
            cacheDirectory / "copy.log", &cancel);
        if (!copied.started || copied.exitCode != 0)
            return fail(L"无法把 Blender 复制到 " + applications.wstring());
    }
    progress(0.93, L"正在检查 Blender Foundation 的代码签名");
    @autoreleasepool {
        if (!SignedByBlenderFoundation(staging))
            return fail(L"Blender 的代码签名无效，已停止安装");
        if (QueryPathAttributes(destination).exists) {
            // Same branch, for example 5.2.5 -> 5.2.6. The old copy stays in the Trash.
            NSError* trashError = nil;
            if (![NSFileManager.defaultManager
                    trashItemAtURL:[NSURL fileURLWithPath:@(destination.c_str())]
                  resultingItemURL:nil error:&trashError])
                return fail(L"无法替换现有的 " + destination.filename().wstring() + L"：" +
                            Utf8ToWide(trashError.localizedDescription.UTF8String ?: ""));
        }
    }
    if (!MovePath(staging, destination, MoveMode::NewDurable))
        return fail(L"无法安装到 " + destination.wstring() + L"：" + LastErrorMessage());
    RemoveFile(package);
    progress(1, L"Blender " + Utf8ToWide(release.version) + L" 安装完成");
    LogInfo("Blender installed; version=" + release.version + "; path=" + destination.string());
    return ResolveBlenderExecutable(destination);
}

}  // namespace rm

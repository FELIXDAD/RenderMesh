// Objective-C view of NodeApp for the SwiftUI application.
//
// The bridge converts the C++ state into immutable snapshots with display text.
// Calls are made on the main thread; long operations report on the main queue.

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, RMTone) {
    RMToneNeutral, RMToneSuccess, RMToneActive, RMToneWarning, RMToneError, RMToneMuted
};

typedef NS_ENUM(NSInteger, RMStage) {
    RMStageRendering, RMStageUploading, RMStageUploadFailed, RMStageReady, RMStageTesting,
    RMStageTestCompleted, RMStageTestFailed, RMStageCompleted, RMStageFailed, RMStageStopped
};

@interface RMComputer : NSObject
@property(nonatomic, readonly, copy) NSString *identifier, *name, *trust, *status, *activity;
@property(nonatomic, readonly, copy) NSString *processor, *graphics, *address, *version;
@property(nonatomic, readonly) RMTone tone;
@property(nonatomic, readonly) BOOL isLocal, isMac;
@end

@interface RMTransfer : NSObject
@property(nonatomic, readonly, copy) NSString *identifier, *name, *hardware, *status, *detail;
@property(nonatomic, readonly) RMTone tone;
@property(nonatomic, readonly) double progress;       // 0...1, negative when not active
@property(nonatomic, readonly) double bytesPerSecond;
@property(nonatomic, readonly) BOOL participating;    // takes part in the job now
@property(nonatomic, readonly) BOOL selectable;       // can be added or removed
@property(nonatomic, readonly) BOOL retryable, isMac;
@end

@interface RMFrame : NSObject
@property(nonatomic, readonly, copy) NSString *identifier, *status, *computer, *package, *error;
@property(nonatomic, readonly) NSInteger number;
@property(nonatomic, readonly) RMTone tone;
@property(nonatomic, readonly, nullable) NSDate *startedAt, *endedAt;
@property(nonatomic, readonly, nullable) NSURL *output, *log;
@property(nonatomic, readonly) BOOL retryable;
@end

@interface RMJob : NSObject
@property(nonatomic, readonly, copy) NSString *identifier, *name, *displayName, *sceneName;
@property(nonatomic, readonly, copy) NSString *stageText, *software, *outputFormat;
@property(nonatomic, readonly) RMStage stage;
@property(nonatomic, readonly) RMTone tone;
@property(nonatomic, readonly) NSInteger priority, frameCount, completed, active, failed, stopped;
@property(nonatomic, readonly) NSInteger firstFrame, lastFrame, frameStep, packageSize;
@property(nonatomic, readonly, copy) NSString *testFrames;
@property(nonatomic, readonly, nullable) NSDate *createdAt, *startedAt, *endedAt;
@property(nonatomic, readonly, nullable) NSURL *source, *outputFolder;
@property(nonatomic, readonly) BOOL requiresGpu, purged;
// Computers with different operating systems take part in this animation.
@property(nonatomic, readonly) BOOL mixedSystems;
@property(nonatomic, readonly, copy) NSArray<RMTransfer *> *transfers;  // participants only
@property(nonatomic, readonly, copy) NSArray<RMFrame *> *frames;        // detail only
@end

@interface RMContribution : NSObject
@property(nonatomic, readonly, copy) NSString *identifier, *package, *jobName, *origin, *address;
@property(nonatomic, readonly, copy) NSString *frames, *completedFrames, *status, *error;
@property(nonatomic, readonly) RMTone tone;
@property(nonatomic, readonly, nullable) NSDate *startedAt, *endedAt;
@end

@interface RMProfile : NSObject <NSCopying>
@property(nonatomic, copy) NSString *identifier, *name, *software, *path;
@end

@interface RMOverview : NSObject
@property(nonatomic, readonly, copy) NSString *statusText, *matchID, *localAddress, *manualStatus;
@property(nonatomic, readonly) RMTone statusTone;
@property(nonatomic, readonly) NSInteger computers, activeJobs, totalFrames, completedFrames;
@property(nonatomic, readonly) NSInteger failedJobs, assignedFrames;
@property(nonatomic, readonly) BOOL sharing, pairing, rendererReady, rendering;
@property(nonatomic, readonly) double idleSeconds;
// A trusted computer runs a newer RenderMesh; empty when none does.
@property(nonatomic, readonly, copy) NSString *newerVersion, *newerVersionComputer;
@end

@interface RMSettings : NSObject
@property(nonatomic, copy) NSString *computerName, *matchID, *theme;
@property(nonatomic) NSInteger idleAfterSeconds;
@property(nonatomic) BOOL sharing, quitOnClose, launchAtLogin, launchHidden, preventSleep;
@property(nonatomic, copy) NSArray<RMProfile *> *profiles;
@property(nonatomic, copy) NSString *activeProfile;
@property(nonatomic, readonly, copy) NSString *blenderPath, *storagePath, *dataPath, *logPath;
@end

@interface RMImportResult : NSObject
@property(nonatomic, readonly, copy, nullable) NSString *jobIdentifier;
@property(nonatomic, readonly, copy) NSString *message;
@property(nonatomic, readonly) BOOL cancelled, canIgnoreWarnings;
@end

@interface RMBlenderRelease : NSObject
@property(nonatomic, readonly, copy) NSString *version, *title;
@property(nonatomic, readonly) BOOL longTermSupport;
@end

NS_SWIFT_UI_ACTOR
@interface RMNode : NSObject
@property(class, nonatomic, readonly) RMNode *shared;
@property(class, nonatomic, readonly) NSString *applicationVersion;

// Development builds only: "hosts", "configure", "installer", "log" or empty.
@property(class, nonatomic, readonly) NSString *developmentView;

// Called on the main thread, at most a few times per second.
@property(nonatomic, copy, nullable) void (NS_SWIFT_UI_ACTOR ^changed)(void);

// nil on success. `busy` is set when another process uses the data folder.
- (nullable NSString *)startWithBusy:(BOOL *)busy;
- (void)stop;

- (RMOverview *)overview;
- (NSArray<RMComputer *> *)computers;
- (NSArray<RMJob *> *)jobs;
- (nullable RMJob *)jobWithIdentifier:(NSString *)identifier NS_SWIFT_NAME(job(_:));
- (NSArray<RMContribution *> *)contributions;
- (uint64_t)jobRevision;

- (RMSettings *)settings;
- (nullable NSString *)saveSettings:(RMSettings *)settings NS_SWIFT_NAME(save(_:));
- (nullable NSString *)setSharing:(BOOL)sharing;
- (nullable NSString *)setMatchID:(NSString *)matchID;
- (nullable NSString *)useBlenderAt:(NSString *)path NS_SWIFT_NAME(useBlender(at:));
- (void)connectTo:(NSString *)endpoint
       completion:(void (NS_SWIFT_UI_ACTOR ^)(BOOL ok, NSString *message))completion NS_SWIFT_NAME(connect(to:completion:));

// Import: read and check the project, then create a job.
- (void)importProject:(NSURL *)project
                 name:(NSString *)name
       ignoreWarnings:(BOOL)ignoreWarnings
           completion:(void (NS_SWIFT_UI_ACTOR ^)(RMImportResult *result))completion;
- (void)cancelOperation;
// Fraction of the running snapshot or migration; negative while unknown.
@property(nonatomic, readonly) double operationProgress;

- (nullable NSString *)configureJob:(NSString *)identifier
                         firstFrame:(NSInteger)first
                          lastFrame:(NSInteger)last
                               step:(NSInteger)step
                        packageSize:(NSInteger)packageSize
                         testFrames:(NSString *)testFrames;
- (nullable NSString *)startJob:(NSString *)identifier;
- (nullable NSString *)stopJob:(NSString *)identifier;
- (nullable NSString *)resumeJob:(NSString *)identifier;
- (nullable NSString *)retryJob:(NSString *)identifier;
- (nullable NSString *)retryFrame:(NSString *)frame inJob:(NSString *)identifier;
- (nullable NSString *)deleteJob:(NSString *)identifier;
- (nullable NSString *)setPriority:(BOOL)prioritised forJob:(NSString *)identifier;
- (void)saveJob:(NSString *)identifier
         toFolder:(NSURL *)folder
       completion:(void (NS_SWIFT_UI_ACTOR ^)(NSString *_Nullable error))completion;

// Every computer that takes part or could take part in the job.
- (NSArray<RMTransfer *> *)hostsForJob:(NSString *)identifier NS_SWIFT_NAME(hosts(forJob:));
- (nullable NSString *)setHosts:(NSArray<NSString *> *)hosts forJob:(NSString *)identifier;
- (nullable NSString *)retryTransferTo:(NSString *)host forJob:(NSString *)identifier;

- (nullable NSString *)deleteContributions:(NSArray<NSString *> *)packages;

// PNG preview of an image format that macOS cannot decode; uses Blender.
- (void)previewForImage:(NSURL *)image
             completion:(void (NS_SWIFT_UI_ACTOR ^)(NSURL *_Nullable preview, NSString *_Nullable error))completion;

- (void)moveStorageTo:(NSURL *)folder
           completion:(void (NS_SWIFT_UI_ACTOR ^)(BOOL ok, NSString *message))completion NS_SWIFT_NAME(moveStorage(to:completion:));

- (void)fetchBlenderReleases:(void (NS_SWIFT_UI_ACTOR ^)(NSArray<RMBlenderRelease *> *releases,
                                       NSString *_Nullable error))completion;
- (void)installBlender:(RMBlenderRelease *)release
              progress:(void (NS_SWIFT_UI_ACTOR ^)(double fraction, NSString *detail))progress
            completion:(void (NS_SWIFT_UI_ACTOR ^)(NSString *_Nullable path, NSString *_Nullable error))completion;
@end

FOUNDATION_EXPORT NSString *const RMLocalComputerIdentifier;

NS_ASSUME_NONNULL_END

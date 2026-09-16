#import <UIKit/UIKit.h>
#import <Foundation/Foundation.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

static BOOL gMNSelfTestEnabled = NO;
static int gMNSelfTestStatus = 0;

static BOOL MNArgumentEquals(const char *lhs, const char *rhs) {
    if (lhs == NULL || rhs == NULL) return NO;
    while (*lhs != '\0' && *rhs != '\0') {
        if (*lhs++ != *rhs++) return NO;
    }
    return *lhs == '\0' && *rhs == '\0';
}

@interface MNNote : NSObject
@property(nonatomic, copy) NSString *title;
@property(nonatomic, copy) NSString *body;
@property(nonatomic, copy) NSString *identifier;
@property(nonatomic, strong) NSDate *modified;
- (NSDictionary *)dictionaryRepresentation;
+ (instancetype)noteFromDictionary:(NSDictionary *)dictionary;
@end

@implementation MNNote
- (instancetype)init {
    if ((self = [super init])) {
        _title = @"Untitled";
        _body = @"";
        _identifier = [[NSUUID UUID] UUIDString];
        _modified = [NSDate date];
    }
    return self;
}
- (NSDictionary *)dictionaryRepresentation {
    return @{ @"title": self.title ?: @"",
              @"body": self.body ?: @"",
              @"id": self.identifier ?: @"",
              @"modified": @([self.modified timeIntervalSince1970]) };
}
+ (instancetype)noteFromDictionary:(NSDictionary *)dictionary {
    MNNote *note = [[MNNote alloc] init];
    if ([dictionary[@"title"] isKindOfClass:[NSString class]]) note.title = dictionary[@"title"];
    if ([dictionary[@"body"] isKindOfClass:[NSString class]]) note.body = dictionary[@"body"];
    if ([dictionary[@"id"] isKindOfClass:[NSString class]]) note.identifier = dictionary[@"id"];
    if ([dictionary[@"modified"] respondsToSelector:@selector(doubleValue)])
        note.modified = [NSDate dateWithTimeIntervalSince1970:[dictionary[@"modified"] doubleValue]];
    return note;
}
@end

@interface MNStore : NSObject
@property(nonatomic, strong) NSMutableArray<MNNote *> *notes;
+ (instancetype)sharedStore;
- (void)load;
- (BOOL)save;
- (MNNote *)createNote;
- (void)deleteNote:(MNNote *)note;
@end

@implementation MNStore
+ (instancetype)sharedStore {
    static MNStore *store;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ store = [[MNStore alloc] init]; });
    return store;
}
- (instancetype)init {
    if ((self = [super init])) _notes = [NSMutableArray array];
    return self;
}
- (NSString *)storagePath {
    NSArray *paths = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
    NSString *directory = paths.count ? paths[0] : NSTemporaryDirectory();
    return [directory stringByAppendingPathComponent:@"mosaic-notes.json"];
}
- (void)load {
    NSData *data = [NSData dataWithContentsOfFile:[self storagePath]];
    if (!data.length) return;
    NSError *error = nil;
    id json = [NSJSONSerialization JSONObjectWithData:data options:0 error:&error];
    if (![json isKindOfClass:[NSArray class]]) return;
    [self.notes removeAllObjects];
    for (id object in (NSArray *)json) {
        if ([object isKindOfClass:[NSDictionary class]])
            [self.notes addObject:[MNNote noteFromDictionary:object]];
    }
}
- (BOOL)save {
    NSMutableArray *objects = [NSMutableArray arrayWithCapacity:self.notes.count];
    for (MNNote *note in self.notes) [objects addObject:[note dictionaryRepresentation]];
    NSError *error = nil;
    NSData *data = [NSJSONSerialization dataWithJSONObject:objects options:0 error:&error];
    return data != nil && [data writeToFile:[self storagePath] atomically:YES];
}
- (MNNote *)createNote {
    MNNote *note = [[MNNote alloc] init];
    note.title = [NSString stringWithFormat:@"Note %lu", (unsigned long)(self.notes.count + 1)];
    [self.notes insertObject:note atIndex:0];
    [self save];
    return note;
}
- (void)deleteNote:(MNNote *)note {
    [self.notes removeObject:note];
    [self save];
}
@end

static NSString *MNHTTPProbe(void) {
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *result = NULL;
    int lookup = getaddrinfo("example.com", "80", &hints, &result);
    if (lookup != 0 || result == NULL) return [NSString stringWithFormat:@"DNS error %d", lookup];

    int fd = -1;
    for (struct addrinfo *it = result; it != NULL; it = it->ai_next) {
        fd = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, it->ai_addr, it->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(result);
    if (fd < 0) return @"Connect failed";

    const char request[] = "GET / HTTP/1.0\r\nHost: example.com\r\nConnection: close\r\n\r\n";
    ssize_t sent = send(fd, request, sizeof(request) - 1U, 0);
    if (sent <= 0) { close(fd); return @"Send failed"; }
    char buffer[512];
    ssize_t received = recv(fd, buffer, sizeof(buffer) - 1U, 0);
    close(fd);
    if (received <= 0) return @"No response";
    buffer[received] = '\0';
    char *lineEnd = strstr(buffer, "\r\n");
    if (lineEnd != NULL) *lineEnd = '\0';
    return [NSString stringWithUTF8String:buffer] ?: @"Invalid response";
}

static void MNRunSelfTest(void) {
    MNStore *store = [MNStore sharedStore];
    NSUInteger originalCount = store.notes.count;
    MNNote *note = [store createNote];
    if (note == nil) { gMNSelfTestStatus = 20; return; }
    note.title = @"Mosaic self-test";
    note.body = @"ARMv7 CRUD + persistence + networking";
    if (![store save]) { gMNSelfTestStatus = 21; return; }
    if (store.notes.count != originalCount + 1U) { gMNSelfTestStatus = 22; return; }

    NSString *network = MNHTTPProbe();
    if (![network hasPrefix:@"HTTP/"]) { gMNSelfTestStatus = 30; return; }

    [store deleteNote:note];
    if (store.notes.count != originalCount) { gMNSelfTestStatus = 23; return; }
    gMNSelfTestStatus = 0;
}

@class MNEditorController;

@interface MNNotesController : UIViewController <UITableViewDataSource, UITableViewDelegate, UISearchBarDelegate>
@property(nonatomic, strong) UITableView *tableView;
@property(nonatomic, strong) UISearchBar *searchBar;
@property(nonatomic, strong) NSArray<MNNote *> *filteredNotes;
- (void)reloadFilter;
@end

@interface MNEditorController : UIViewController
@property(nonatomic, strong) MNNote *note;
@property(nonatomic, strong) UITextField *titleField;
@property(nonatomic, strong) UITextView *bodyView;
@property(nonatomic, strong) UILabel *networkStatus;
- (instancetype)initWithNote:(MNNote *)note;
@end

@implementation MNNotesController
- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Mosaic Notes";
    self.view.backgroundColor = [UIColor whiteColor];

    self.searchBar = [[UISearchBar alloc] initWithFrame:CGRectMake(0, 0, 320, 48)];
    self.searchBar.placeholder = @"Search notes";
    self.searchBar.delegate = self;
    [self.view addSubview:self.searchBar];

    self.tableView = [[UITableView alloc] initWithFrame:CGRectMake(0, 48, 320, 456)
                                                  style:UITableViewStylePlain];
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    [self.view addSubview:self.tableView];

    UIButton *newButton = [UIButton buttonWithType:UIButtonTypeSystem];
    newButton.frame = CGRectMake(16, 512, 140, 44);
    [newButton setTitle:@"New Note" forState:UIControlStateNormal];
    [newButton addTarget:self action:@selector(createNote:) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:newButton];

    UIButton *networkButton = [UIButton buttonWithType:UIButtonTypeSystem];
    networkButton.frame = CGRectMake(164, 512, 140, 44);
    [networkButton setTitle:@"Network Test" forState:UIControlStateNormal];
    [networkButton addTarget:self action:@selector(networkTest:) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:networkButton];

    [self reloadFilter];
}
- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self reloadFilter];
    [self.tableView reloadData];
}
- (void)reloadFilter {
    NSString *query = self.searchBar.text;
    if (!query.length) {
        self.filteredNotes = [[MNStore sharedStore].notes copy];
        return;
    }
    NSPredicate *predicate = [NSPredicate predicateWithBlock:^BOOL(MNNote *note, NSDictionary *bindings) {
        (void)bindings;
        return [note.title rangeOfString:query options:NSCaseInsensitiveSearch].location != NSNotFound ||
               [note.body rangeOfString:query options:NSCaseInsensitiveSearch].location != NSNotFound;
    }];
    self.filteredNotes = [[MNStore sharedStore].notes filteredArrayUsingPredicate:predicate];
}
- (void)createNote:(id)sender {
    (void)sender;
    MNNote *note = [[MNStore sharedStore] createNote];
    MNEditorController *editor = [[MNEditorController alloc] initWithNote:note];
    [self.navigationController pushViewController:editor animated:YES];
}
- (void)networkTest:(id)sender {
    (void)sender;
    NSString *result = MNHTTPProbe();
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"Network"
                                                                   message:result
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}
- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return (NSInteger)self.filteredNotes.count;
}
- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
    static NSString *identifier = @"NoteCell";
    UITableViewCell *cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (!cell) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:identifier];
    MNNote *note = self.filteredNotes[(NSUInteger)indexPath.row];
    cell.textLabel.text = note.title;
    cell.detailTextLabel.text = note.body.length ? note.body : @"Empty note";
    return cell;
}
- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
    (void)tableView;
    MNNote *note = self.filteredNotes[(NSUInteger)indexPath.row];
    [self.navigationController pushViewController:[[MNEditorController alloc] initWithNote:note] animated:YES];
}
- (void)searchBar:(UISearchBar *)searchBar textDidChange:(NSString *)searchText {
    (void)searchBar; (void)searchText;
    [self reloadFilter];
    [self.tableView reloadData];
}
@end

@implementation MNEditorController
- (instancetype)initWithNote:(MNNote *)note {
    if ((self = [super init])) _note = note;
    return self;
}
- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Edit Note";
    self.view.backgroundColor = [UIColor whiteColor];

    self.titleField = [[UITextField alloc] initWithFrame:CGRectMake(16, 20, 288, 40)];
    self.titleField.borderStyle = UITextBorderStyleRoundedRect;
    self.titleField.placeholder = @"Title";
    self.titleField.text = self.note.title;
    [self.view addSubview:self.titleField];

    self.bodyView = [[UITextView alloc] initWithFrame:CGRectMake(16, 72, 288, 330)];
    self.bodyView.text = self.note.body;
    [self.view addSubview:self.bodyView];

    UIButton *saveButton = [UIButton buttonWithType:UIButtonTypeSystem];
    saveButton.frame = CGRectMake(16, 416, 88, 44);
    [saveButton setTitle:@"Save" forState:UIControlStateNormal];
    [saveButton addTarget:self action:@selector(save:) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:saveButton];

    UIButton *deleteButton = [UIButton buttonWithType:UIButtonTypeSystem];
    deleteButton.frame = CGRectMake(116, 416, 88, 44);
    [deleteButton setTitle:@"Delete" forState:UIControlStateNormal];
    [deleteButton addTarget:self action:@selector(confirmDelete:) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:deleteButton];

    UIButton *networkButton = [UIButton buttonWithType:UIButtonTypeSystem];
    networkButton.frame = CGRectMake(216, 416, 88, 44);
    [networkButton setTitle:@"HTTP" forState:UIControlStateNormal];
    [networkButton addTarget:self action:@selector(network:) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:networkButton];

    self.networkStatus = [[UILabel alloc] initWithFrame:CGRectMake(16, 470, 288, 70)];
    self.networkStatus.numberOfLines = 0;
    self.networkStatus.text = @"Offline-ready · HTTP probe optional";
    [self.view addSubview:self.networkStatus];
}
- (void)save:(id)sender {
    (void)sender;
    self.note.title = self.titleField.text.length ? self.titleField.text : @"Untitled";
    self.note.body = self.bodyView.text ?: @"";
    self.note.modified = [NSDate date];
    [[MNStore sharedStore] save];
    self.title = @"Saved";
}
- (void)confirmDelete:(id)sender {
    (void)sender;
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"Delete Note"
                                                                   message:@"This cannot be undone."
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"Delete" style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction *action) {
        (void)action;
        MNEditorController *strongSelf = weakSelf;
        if (!strongSelf) return;
        [[MNStore sharedStore] deleteNote:strongSelf.note];
        [strongSelf.navigationController popViewControllerAnimated:YES];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}
- (void)network:(id)sender {
    (void)sender;
    self.networkStatus.text = MNHTTPProbe();
}
@end

@interface MNAppDelegate : UIResponder <UIApplicationDelegate>
@property(nonatomic, strong) UIWindow *window;
@end

@implementation MNAppDelegate
- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)options {
    (void)application; (void)options;
    [[MNStore sharedStore] load];
    if ([MNStore sharedStore].notes.count == 0) {
        MNNote *welcome = [[MNStore sharedStore] createNote];
        welcome.title = @"Welcome to Mosaic Notes";
        welcome.body = @"ARMv7 guest · UIKit · JSON persistence · HTTP sockets";
        [[MNStore sharedStore] save];
    }
    self.window = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
    MNNotesController *notes = [[MNNotesController alloc] init];
    UINavigationController *navigation = [[UINavigationController alloc] initWithRootViewController:notes];
    self.window.rootViewController = navigation;
    [self.window makeKeyAndVisible];
    if (gMNSelfTestEnabled) MNRunSelfTest();
    return YES;
}
@end

int main(int argc, char **argv) {
    for (int index = 1; index < argc; ++index) {
        if (MNArgumentEquals(argv[index], "--self-test")) gMNSelfTestEnabled = YES;
    }
    @autoreleasepool {
        int result = UIApplicationMain(argc, argv, nil, NSStringFromClass([MNAppDelegate class]));
        return gMNSelfTestEnabled ? gMNSelfTestStatus : result;
    }
}

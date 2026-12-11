#include "main_window.h"
#include "html_extractor.h"
#include "settings_dialog.h"

#include <QAbstractItemView>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTableView>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <unordered_map>

namespace endpaper {

namespace {

std::vector<MinifluxCategory> with_all_category(const std::vector<MinifluxCategory>& cats) {
    std::vector<MinifluxCategory> out;
    out.reserve(cats.size() + 1);
    MinifluxCategory all{-1, "All Categories", 0};
    for (const auto& c : cats) {
        all.unread_count += c.unread_count;
    }
    out.push_back(std::move(all));
    out.insert(out.end(), cats.begin(), cats.end());
    return out;
}

template <typename ModelPtr>
StubResolver make_resolver(int sourceIndex,
                           ModelPtr mfFetcher,
                           HtmlExtractor* htmlExtractor,
                           const std::atomic<bool>* cancelFlag) {
    if (sourceIndex == 1) {
        return [mfFetcher, cancelFlag](const StageItem& it) {
            return mfFetcher->fetch_original_content(it.source_id, cancelFlag).get();
        };
    }
    if (sourceIndex == 2) {
        return [htmlExtractor, cancelFlag](const StageItem& it) {
            return it.url.empty() ? std::string{} : htmlExtractor->fetch_and_extract(it.url, cancelFlag).get();
        };
    }
    return {};
}

int64_t parseArticleTimestamp(const std::string& raw) {
    QString s = QString::fromStdString(raw).trimmed();
    if (s.isEmpty()) return 0;
    QDateTime dt = QDateTime::fromString(s, Qt::RFC2822Date);
    if (!dt.isValid()) dt = QDateTime::fromString(s, Qt::ISODateWithMs);
    if (!dt.isValid()) dt = QDateTime::fromString(s, Qt::ISODate);
    return dt.isValid() ? dt.toMSecsSinceEpoch() : 0;
}

QString semanticColorStyle(const QPalette& pal, bool isError, bool isPositive) {
    bool dark = pal.color(QPalette::Window).lightness() < 128;
    if (isError) {
        return dark ? QStringLiteral("color: #ff8a80; font-weight: bold;")
                    : QStringLiteral("color: #b3261e; font-weight: bold;");
    }
    if (isPositive) {
        return dark ? QStringLiteral("color: #7bd88f;")
                    : QStringLiteral("color: #1b6e3c;");
    }
    return {};
}

QLabel* createViewportPlaceholder(QWidget* viewport) {
    auto* layout = new QVBoxLayout(viewport);
    layout->setContentsMargins(16, 16, 16, 16);
    auto* label = new QLabel(viewport);
    label->setAlignment(Qt::AlignCenter);
    label->setWordWrap(true);
    label->setEnabled(false);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    layout->addStretch(1);
    layout->addWidget(label);
    layout->addStretch(1);
    return label;
}

QIcon iconForFolder(const std::string& name, bool isAccountRoot) {
    if (isAccountRoot) return QIcon::fromTheme(QStringLiteral("folder-mail"));
    QString lower = QString::fromStdString(name).trimmed().toLower();
    if (lower == "inbox") return QIcon::fromTheme(QStringLiteral("mail-folder-inbox"));
    if (lower == "sent" || lower == "sent-mail" || lower == "sent mail" ||
        lower == "sent items" || lower == "sent messages") {
        return QIcon::fromTheme(QStringLiteral("mail-folder-sent"));
    }
    if (lower == "outbox") return QIcon::fromTheme(QStringLiteral("mail-folder-outbox"));
    if (lower == "trash" || lower == "bin" || lower == "deleted" ||
        lower == "deleted items" || lower == "deleted messages") {
        return QIcon::fromTheme(QStringLiteral("user-trash"));
    }
    if (lower == "draft" || lower == "drafts") {
        return QIcon::fromTheme(QStringLiteral("document-edit"));
    }
    return QIcon::fromTheme(QStringLiteral("folder"));
}

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// ArticleTableModel
// ═════════════════════════════════════════════════════════════════════════════

ArticleTableModel::ArticleTableModel(QObject* parent)
    : QAbstractTableModel(parent) {}

int ArticleTableModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

int ArticleTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant ArticleTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_rows.size())) {
        return {};
    }
    const ArticleRow& r = m_rows[static_cast<size_t>(index.row())];

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
            case TitleColumn:
                return r.title.empty() ? QString("(Untitled)") : QString::fromStdString(r.title);
            case AuthorColumn:
                return QString::fromStdString(r.author);
            case DateColumn:
                return QString::fromStdString(r.date);
            default:
                return {};
        }
    }
    if (role == Qt::CheckStateRole && index.column() == TitleColumn) {
        return r.selected ? Qt::Checked : Qt::Unchecked;
    }
    if (role == Qt::FontRole && index.column() == TitleColumn && r.selected) {
        QFont f;
        f.setBold(true);
        return f;
    }
    if (role == Qt::ToolTipRole) {
        QString tip = r.title.empty() ? QString("(Untitled)") : QString::fromStdString(r.title);
        if (!r.author.empty()) tip += "\nAuthor: " + QString::fromStdString(r.author);
        if (!r.date.empty()) tip += "\nDate: " + QString::fromStdString(r.date);
        if (!r.url.empty()) tip += "\n" + QString::fromStdString(r.url);
        return tip;
    }
    return {};
}

bool ArticleTableModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (!index.isValid() || index.column() != TitleColumn || role != Qt::CheckStateRole) {
        return false;
    }
    if (index.row() < 0 || index.row() >= static_cast<int>(m_rows.size())) {
        return false;
    }
    bool next = (value.toInt() == Qt::Checked);
    ArticleRow& row = m_rows[static_cast<size_t>(index.row())];
    if (row.selected == next) return false;

    row.selected = next;
    m_selectedCount += next ? 1 : -1;
    emitRowCheckRange(index.row(), index.row());
    emit selectionChanged();
    return true;
}

QVariant ArticleTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
        case TitleColumn: return QString("Title");
        case AuthorColumn: return QString("Author");
        case DateColumn: return QString("Date");
        default: return {};
    }
}

Qt::ItemFlags ArticleTableModel::flags(const QModelIndex& index) const {
    if (!index.isValid()) return Qt::NoItemFlags;
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (index.column() == TitleColumn) {
        f |= Qt::ItemIsUserCheckable;
    }
    return f;
}

void ArticleTableModel::setArticles(std::vector<ArticleRow> rows) {
    beginResetModel();
    m_rows = std::move(rows);
    m_selectedCount = 0;
    for (auto& r : m_rows) {
        if (r.timestamp == 0 && !r.date.empty()) {
            r.timestamp = parseArticleTimestamp(r.date);
        }
        if (r.selected) ++m_selectedCount;
    }
    endResetModel();
    emit selectionChanged();
}

void ArticleTableModel::clear() {
    setArticles({});
}

void ArticleTableModel::emitRowCheckRange(int firstRow, int lastRow) {
    if (firstRow > lastRow || firstRow < 0) return;
    emit dataChanged(
        index(firstRow, TitleColumn),
        index(lastRow, TitleColumn),
        {Qt::CheckStateRole, Qt::FontRole});
}

void ArticleTableModel::toggleRows(const std::vector<int>& sourceRows) {
    if (sourceRows.empty()) return;
    bool anyUnchecked = false;
    for (int r : sourceRows) {
        if (r >= 0 && r < static_cast<int>(m_rows.size()) && !m_rows[static_cast<size_t>(r)].selected) {
            anyUnchecked = true;
            break;
        }
    }
    setRowsSelected(sourceRows, anyUnchecked);
}

void ArticleTableModel::setRowsSelected(const std::vector<int>& sourceRows, bool selected) {
    int minChanged = static_cast<int>(m_rows.size());
    int maxChanged = -1;
    for (int r : sourceRows) {
        if (r < 0 || r >= static_cast<int>(m_rows.size())) continue;
        ArticleRow& row = m_rows[static_cast<size_t>(r)];
        if (row.selected != selected) {
            row.selected = selected;
            m_selectedCount += selected ? 1 : -1;
            minChanged = std::min(minChanged, r);
            maxChanged = std::max(maxChanged, r);
        }
    }
    if (maxChanged >= minChanged) {
        emitRowCheckRange(minChanged, maxChanged);
        emit selectionChanged();
    }
}

const ArticleRow* ArticleTableModel::rowAt(int sourceRow) const {
    if (sourceRow < 0 || sourceRow >= static_cast<int>(m_rows.size())) return nullptr;
    return &m_rows[static_cast<size_t>(sourceRow)];
}

std::vector<int> ArticleTableModel::selectedSourceRows() const {
    std::vector<int> rows;
    rows.reserve(static_cast<size_t>(std::max(0, m_selectedCount)));
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        if (m_rows[static_cast<size_t>(i)].selected) {
            rows.push_back(i);
        }
    }
    return rows;
}

std::vector<StageItem> ArticleTableModel::selectedItems() const {
    std::vector<StageItem> out;
    out.reserve(static_cast<size_t>(std::max(0, m_selectedCount)));
    for (const auto& r : m_rows) {
        if (!r.selected) continue;
        out.push_back(StageItem{r.title, r.author, r.html_body, r.source_id, r.url});
    }
    return out;
}

std::optional<StageItem> ArticleTableModel::stageItemAt(int sourceRow) const {
    const ArticleRow* r = rowAt(sourceRow);
    if (!r) return std::nullopt;
    return StageItem{r->title, r->author, r->html_body, r->source_id, r->url};
}

// ═════════════════════════════════════════════════════════════════════════════
// ArticleFilterProxy
// ═════════════════════════════════════════════════════════════════════════════

ArticleFilterProxy::ArticleFilterProxy(QObject* parent)
    : QSortFilterProxyModel(parent) {}

template <typename Fn>
void ArticleFilterProxy::refreshFilter(Fn&& update) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
    update();
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    update();
    invalidateFilter();
#endif
}

void ArticleFilterProxy::setFilterString(const QString& query) {
    if (m_filterString == query) return;
    refreshFilter([&]() {
        m_filterString = query;
        m_compiledFilter = CompiledArticleFilter(m_filterString.toStdString(), m_fuzzySearch);
    });
}

void ArticleFilterProxy::setFuzzySearch(bool fuzzy) {
    if (m_fuzzySearch == fuzzy) return;
    refreshFilter([&]() {
        m_fuzzySearch = fuzzy;
        m_compiledFilter = CompiledArticleFilter(m_filterString.toStdString(), m_fuzzySearch);
    });
}

std::vector<int> ArticleFilterProxy::visibleSourceRows() const {
    std::vector<int> rows;
    int count = rowCount();
    rows.reserve(static_cast<size_t>(count));
    for (int r = 0; r < count; ++r) {
        rows.push_back(mapToSource(index(r, 0)).row());
    }
    return rows;
}

bool ArticleFilterProxy::filterAcceptsRow(int sourceRow, const QModelIndex&) const {
    const auto* model = qobject_cast<const ArticleTableModel*>(sourceModel());
    if (!model) return false;
    const ArticleRow* row = model->rowAt(sourceRow);
    if (!row) return false;
    return m_compiledFilter.matches(row->title, row->author);
}

bool ArticleFilterProxy::lessThan(const QModelIndex& left, const QModelIndex& right) const {
    const auto* model = qobject_cast<const ArticleTableModel*>(sourceModel());
    if (!model) return QSortFilterProxyModel::lessThan(left, right);
    const ArticleRow* a = model->rowAt(left.row());
    const ArticleRow* b = model->rowAt(right.row());
    if (!a || !b) return QSortFilterProxyModel::lessThan(left, right);

    switch (left.column()) {
        case ArticleTableModel::TitleColumn:
            return QString::fromStdString(a->title).compare(QString::fromStdString(b->title), Qt::CaseInsensitive) < 0;
        case ArticleTableModel::AuthorColumn:
            return QString::fromStdString(a->author).compare(QString::fromStdString(b->author), Qt::CaseInsensitive) < 0;
        case ArticleTableModel::DateColumn:
            if (a->timestamp != b->timestamp) return a->timestamp < b->timestamp;
            return a->date < b->date;
        default:
            return left.row() < right.row();
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// MainWindow
// ═════════════════════════════════════════════════════════════════════════════

MainWindow::MainWindow(Config& config,
                       Database& db,
                       AkonadiFetcher& fetcher,
                       RssFetcher& rssFetcher,
                       MinifluxFetcher& minifluxFetcher,
                       HtmlExtractor& htmlExtractor,
                       QWidget* parent)
    : QMainWindow(parent)
    , m_config(config)
    , m_db(db)
    , m_fetcher(fetcher)
    , m_rssFetcher(rssFetcher)
    , m_minifluxFetcher(minifluxFetcher)
    , m_htmlExtractor(htmlExtractor)
    , m_akonadiAvailable(fetcher.is_available())
{
    setWindowTitle("Endpaper");
    resize(1160, 740);

    if (rememberState()) {
        m_activeSource = std::clamp(m_config.get_int("state", "last_page_index", 0), 0, 2);
        m_selectedBookId = m_config.get_int64("general", "selected_book_id", -1);
        m_lastKMailCollectionId = m_config.get_int64("state", "last_kmail_collection_id", -1);
        m_lastMfCategoryId = m_config.get_int64("state", "last_miniflux_category_id", -1);
        m_mfStatusFilter = std::clamp(m_config.get_int("state", "last_miniflux_status_filter", 0), 0, 2);
        m_lastRssFeedId = m_config.get_int64("state", "last_rss_feed_id", -1);
    }

    setupUi();
    setupShortcuts();

    m_folderPrefs = m_db.load_folder_prefs();
    loadCachedMetadata();
    loadRssFeedsIntoList();
    refreshBooks();
    setActiveSource(m_activeSource);
    updateAkonadiFooter();
    setStatus("Ready");

    QWidget* focusTarget = (m_activeSource == 0) ? static_cast<QWidget*>(m_kmailFolderTree)
                         : (m_activeSource == 1) ? static_cast<QWidget*>(m_mfCategoryList)
                                                 : static_cast<QWidget*>(m_rssFeedList);
    focusTarget->setFocus();
}

MainWindow::~MainWindow() {
    if (m_opCancel) {
        m_opCancel->store(true);
    }
    m_workers.request_stop();
    m_fetcher.stop();
    m_workers.stop_and_join();
}

void MainWindow::setupUi() {
    for (int i = 0; i < 3; ++i) {
        m_articleModels[i] = new ArticleTableModel(this);
        connect(m_articleModels[i], &ArticleTableModel::selectionChanged,
                this, &MainWindow::updateStageButtonLabel);
    }
    m_articleProxy = new ArticleFilterProxy(this);
    m_articleProxy->setFuzzySearch(fuzzySearch());
    m_articleProxy->setSourceModel(m_articleModels[0]);

    buildToolBar();

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->addWidget(buildSourcesPane());
    m_splitter->addWidget(buildArticlesPane());
    m_splitter->addWidget(buildQueuePane());
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setStretchFactor(2, 0);
    m_splitter->setSizes({220, 580, 320});
    setCentralWidget(m_splitter);

    m_statusLabel = new QLabel("Ready", this);
    m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    statusBar()->addWidget(m_statusLabel, 1);

    m_openOutputBtn = new QToolButton(this);
    m_openOutputBtn->setText("Open Folder");
    m_openOutputBtn->setIcon(QIcon::fromTheme(QStringLiteral("folder-open")));
    m_openOutputBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_openOutputBtn->setAutoRaise(true);
    m_openOutputBtn->setToolTip("Open folder containing the built EPUB");
    m_openOutputBtn->setVisible(false);
    connect(m_openOutputBtn, &QToolButton::clicked, this, [this]() {
        if (!m_lastBuiltOutputDir.isEmpty()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_lastBuiltOutputDir));
        }
    });
    statusBar()->addPermanentWidget(m_openOutputBtn);

    m_busyBar = new QProgressBar(this);
    m_busyBar->setRange(0, 0);
    m_busyBar->setFixedWidth(110);
    m_busyBar->setTextVisible(false);
    m_busyBar->setVisible(false);
    statusBar()->addPermanentWidget(m_busyBar);

    m_cancelBtn = new QToolButton(this);
    m_cancelBtn->setText("Cancel");
    m_cancelBtn->setIcon(QIcon::fromTheme(QStringLiteral("process-stop")));
    m_cancelBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_cancelBtn->setAutoRaise(true);
    m_cancelBtn->setToolTip("Cancel current operation (Esc)");
    m_cancelBtn->setVisible(false);
    connect(m_cancelBtn, &QToolButton::clicked, this, &MainWindow::cancelActiveOperation);
    statusBar()->addPermanentWidget(m_cancelBtn);

    buildMenuBar();
    if (rememberState()) {
        restoreUiState();
    }
}

void MainWindow::buildToolBar() {
    m_toolBar = addToolBar("Workspace");
    m_toolBar->setObjectName("mainToolbar");
    m_toolBar->setMovable(false);
    m_toolBar->setFloatable(false);
    m_toolBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    m_sourceBtnGroup = new QButtonGroup(this);
    m_sourceBtnGroup->setExclusive(true);

    struct SourceMeta {
        const char* label;
        const char* icon;
        const char* tip;
    };
    static const SourceMeta kSources[3] = {
        {"KMail", "mail-folder-inbox", "KMail folders (Ctrl+1, F1)"},
        {"Miniflux", "view-web-browser-dom-tree", "Miniflux categories (Ctrl+2, F2)"},
        {"RSS", "application-rss+xml", "RSS feeds (Ctrl+3, F3)"},
    };
    for (int i = 0; i < 3; ++i) {
        auto* btn = new QToolButton(this);
        btn->setText(kSources[i].label);
        btn->setIcon(QIcon::fromTheme(kSources[i].icon));
        btn->setToolTip(kSources[i].tip);
        btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        btn->setCheckable(true);
        btn->setAutoRaise(true);
        m_sourceBtnGroup->addButton(btn, i);
        m_toolBar->addWidget(btn);
        m_sourceBtns[i] = btn;
        connect(btn, &QToolButton::clicked, this, [this, i]() { setActiveSource(i); });
    }

    auto* spacer = new QWidget(this);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_toolBar->addWidget(spacer);

    m_settingsBtn = new QToolButton(this);
    m_settingsBtn->setText("&Settings…");
    m_settingsBtn->setIcon(QIcon::fromTheme("configure"));
    m_settingsBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_settingsBtn->setAutoRaise(true);
    m_settingsBtn->setToolTip("Configure Endpaper (Ctrl+,)");
    connect(m_settingsBtn, &QToolButton::clicked, this, &MainWindow::openSettings);
    m_toolBar->addWidget(m_settingsBtn);

    m_toolBar->addSeparator();
    m_toolBar->addWidget(new QLabel(" Book: ", this));

    m_bookCombo = new QComboBox(this);
    m_bookCombo->setAccessibleName("Active book");
    m_bookCombo->setToolTip("Select active book for staging and EPUB export");
    m_bookCombo->setMinimumContentsLength(22);
    m_bookCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    connect(m_bookCombo, QOverload<int>::of(&QComboBox::activated), this, &MainWindow::onBookActivated);
    m_toolBar->addWidget(m_bookCombo);

    m_newBookBtn = new QToolButton(this);
    m_newBookBtn->setText("Create Book");
    m_newBookBtn->setAccessibleName("Create new book");
    m_newBookBtn->setIcon(QIcon::fromTheme("document-new"));
    m_newBookBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_newBookBtn->setAutoRaise(true);
    m_newBookBtn->setToolTip("Create a new book (Ctrl+N)");
    connect(m_newBookBtn, &QToolButton::clicked, this, &MainWindow::createBookInteractive);
    m_toolBar->addWidget(m_newBookBtn);

    m_delBookBtn = new QToolButton(this);
    m_delBookBtn->setText("Delete Book");
    m_delBookBtn->setAccessibleName("Delete active book");
    m_delBookBtn->setIcon(QIcon::fromTheme("edit-delete"));
    m_delBookBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_delBookBtn->setAutoRaise(true);
    m_delBookBtn->setToolTip("Delete active book");
    connect(m_delBookBtn, &QToolButton::clicked, this, &MainWindow::deleteActiveBookInteractive);
    m_toolBar->addWidget(m_delBookBtn);

    m_toolBar->addSeparator();

    m_queueToggleBtn = new QToolButton(this);
    m_queueToggleBtn->setText("&Queue");
    m_queueToggleBtn->setAccessibleName("Toggle book queue sidebar");
    m_queueToggleBtn->setIcon(QIcon::fromTheme("sidebar-collapse-right"));
    m_queueToggleBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_queueToggleBtn->setAutoRaise(true);
    m_queueToggleBtn->setCheckable(true);
    m_queueToggleBtn->setChecked(true);
    m_queueToggleBtn->setToolTip("Show or hide book queue sidebar (Ctrl+\\, F4)");
    m_toolBar->addWidget(m_queueToggleBtn);

    m_menuBtn = new QToolButton(this);
    m_menuBtn->setText("Menu");
    m_menuBtn->setAccessibleName("Application menu");
    m_menuBtn->setIcon(QIcon::fromTheme(QStringLiteral("application-menu")));
    m_menuBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_menuBtn->setPopupMode(QToolButton::InstantPopup);
    m_menuBtn->setToolTip("Application menu");
    m_menuBtn->setAutoRaise(true);
    m_menuBtnAction = m_toolBar->addWidget(m_menuBtn);
}

QWidget* MainWindow::buildSourcesPane() {
    auto* sourcesPane = new QWidget(m_splitter);
    sourcesPane->setMinimumWidth(190);
    auto* sourcesLayout = new QVBoxLayout(sourcesPane);
    sourcesLayout->setContentsMargins(6, 6, 4, 6);
    sourcesLayout->setSpacing(4);

    auto* srcHdrRow = new QHBoxLayout();
    m_sourceHeaderLabel = new QLabel("KMail Folders", sourcesPane);
    QFont hdrFont = m_sourceHeaderLabel->font();
    hdrFont.setBold(true);
    m_sourceHeaderLabel->setFont(hdrFont);

    m_manageFoldersBtn = new QToolButton(sourcesPane);
    m_manageFoldersBtn->setIcon(QIcon::fromTheme("view-filter"));
    m_manageFoldersBtn->setText("Manage Folders");
    m_manageFoldersBtn->setAccessibleName("Manage visible KMail folders");
    m_manageFoldersBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_manageFoldersBtn->setAutoRaise(true);
    m_manageFoldersBtn->setToolTip("Configure visible KMail accounts and folders…");
    connect(m_manageFoldersBtn, &QToolButton::clicked, this, &MainWindow::openFolderVisibilityDialog);

    m_refreshSourceBtn = new QToolButton(sourcesPane);
    m_refreshSourceBtn->setIcon(QIcon::fromTheme("view-refresh"));
    m_refreshSourceBtn->setText("Refresh");
    m_refreshSourceBtn->setAccessibleName("Refresh current source");
    m_refreshSourceBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_refreshSourceBtn->setAutoRaise(true);
    m_refreshSourceBtn->setToolTip("Refresh current source (Ctrl+R, F5)");
    connect(m_refreshSourceBtn, &QToolButton::clicked, this, &MainWindow::refreshCurrentSource);

    srcHdrRow->addWidget(m_sourceHeaderLabel, 1);
    srcHdrRow->addWidget(m_manageFoldersBtn);
    srcHdrRow->addWidget(m_refreshSourceBtn);
    sourcesLayout->addLayout(srcHdrRow);

    m_sourceStack = new QStackedWidget(sourcesPane);

    // Source 0: KMail
    auto* kmailContainer = new QWidget(m_sourceStack);
    auto* kmailLayout = new QVBoxLayout(kmailContainer);
    kmailLayout->setContentsMargins(0, 0, 0, 0);
    kmailLayout->setSpacing(4);
    m_kmailFolderTree = new QTreeWidget(kmailContainer);
    m_kmailFolderTree->setHeaderHidden(true);
    m_kmailFolderTree->setIndentation(14);
    m_kmailFolderTree->setAnimated(true);
    m_kmailFolderTree->setUniformRowHeights(true);
    m_kmailFolderTree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_kmailFolderTree->installEventFilter(this);
    m_kmailEmptyLabel = createViewportPlaceholder(m_kmailFolderTree->viewport());
    connect(m_kmailFolderTree, &QTreeWidget::itemClicked, this, &MainWindow::activateKMailFolderItem);
    connect(m_kmailFolderTree, &QTreeWidget::customContextMenuRequested,
            this, &MainWindow::showKMailFolderContextMenu);
    connect(m_kmailFolderTree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (m_rebuildingFolders || !item) return;
        int64_t cid = item->data(0, Qt::UserRole).toLongLong();
        if (cid != -1 && cid != -2) m_expandedFolders.insert(cid);
    });
    connect(m_kmailFolderTree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) {
        if (m_rebuildingFolders || !item) return;
        int64_t cid = item->data(0, Qt::UserRole).toLongLong();
        if (cid != -1 && cid != -2) m_expandedFolders.erase(cid);
    });
    m_akonadiStatusLabel = new QLabel(kmailContainer);
    kmailLayout->addWidget(m_kmailFolderTree, 1);
    kmailLayout->addWidget(m_akonadiStatusLabel);
    m_sourceStack->addWidget(kmailContainer);

    // Source 1: Miniflux
    m_mfCategoryList = new QListWidget(m_sourceStack);
    m_mfCategoryList->installEventFilter(this);
    m_mfEmptyLabel = createViewportPlaceholder(m_mfCategoryList->viewport());
    connect(m_mfCategoryList, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        m_lastMfCategoryId = item->data(Qt::UserRole).toLongLong();
        persistInt64("state", "last_miniflux_category_id", m_lastMfCategoryId);
        fetchMinifluxEntries();
    });
    m_sourceStack->addWidget(m_mfCategoryList);

    // Source 2: RSS
    auto* rssContainer = new QWidget(m_sourceStack);
    auto* rssLayout = new QVBoxLayout(rssContainer);
    rssLayout->setContentsMargins(0, 0, 0, 0);
    rssLayout->setSpacing(4);

    m_rssFeedList = new QListWidget(rssContainer);
    m_rssFeedList->installEventFilter(this);
    m_rssEmptyLabel = createViewportPlaceholder(m_rssFeedList->viewport());
    connect(m_rssFeedList, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        fetchRssEntries(item->data(Qt::UserRole).toLongLong());
    });
    rssLayout->addWidget(m_rssFeedList, 1);

    m_rssAddWidget = new QWidget(rssContainer);
    auto* rssAddForm = new QVBoxLayout(m_rssAddWidget);
    rssAddForm->setContentsMargins(0, 2, 0, 2);
    rssAddForm->setSpacing(3);
    m_rssTitleEdit = new QLineEdit(m_rssAddWidget);
    m_rssTitleEdit->setPlaceholderText("Feed title");
    m_rssUrlEdit = new QLineEdit(m_rssAddWidget);
    m_rssUrlEdit->setPlaceholderText("https://example.com/feed.xml");
    connect(m_rssUrlEdit, &QLineEdit::returnPressed, this, &MainWindow::submitRssFeed);

    auto* rssAddBtns = new QHBoxLayout();
    auto* rssConfirmAddBtn = new QPushButton("&Add", m_rssAddWidget);
    auto* rssCancelAddBtn = new QPushButton("&Cancel", m_rssAddWidget);
    connect(rssConfirmAddBtn, &QPushButton::clicked, this, &MainWindow::submitRssFeed);
    connect(rssCancelAddBtn, &QPushButton::clicked, this, [this]() { toggleRssAddBar(false); });
    rssAddBtns->addWidget(rssConfirmAddBtn);
    rssAddBtns->addWidget(rssCancelAddBtn);

    rssAddForm->addWidget(m_rssTitleEdit);
    rssAddForm->addWidget(m_rssUrlEdit);
    rssAddForm->addLayout(rssAddBtns);
    m_rssAddWidget->setVisible(false);
    rssLayout->addWidget(m_rssAddWidget);

    auto* rssActionRow = new QHBoxLayout();
    m_rssToggleAddBtn = new QToolButton(rssContainer);
    m_rssToggleAddBtn->setText("Add Feed");
    m_rssToggleAddBtn->setAccessibleName("Add RSS feed");
    m_rssToggleAddBtn->setIcon(QIcon::fromTheme("list-add"));
    m_rssToggleAddBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_rssToggleAddBtn->setCheckable(true);
    connect(m_rssToggleAddBtn, &QToolButton::toggled, this, &MainWindow::toggleRssAddBar);

    m_rssRemoveBtn = new QToolButton(rssContainer);
    m_rssRemoveBtn->setText("Remove");
    m_rssRemoveBtn->setAccessibleName("Remove selected RSS feed");
    m_rssRemoveBtn->setIcon(QIcon::fromTheme("list-remove"));
    m_rssRemoveBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_rssRemoveBtn->setToolTip("Remove selected RSS feed (Del)");
    connect(m_rssRemoveBtn, &QToolButton::clicked, this, &MainWindow::removeSelectedRssFeed);
    connect(m_rssFeedList, &QListWidget::currentRowChanged, this, [this](int) {
        m_rssRemoveBtn->setEnabled(!m_busy && m_rssFeedList->currentItem() != nullptr);
    });

    rssActionRow->addWidget(m_rssToggleAddBtn);
    rssActionRow->addStretch();
    rssActionRow->addWidget(m_rssRemoveBtn);
    rssLayout->addLayout(rssActionRow);

    m_sourceStack->addWidget(rssContainer);
    sourcesLayout->addWidget(m_sourceStack, 1);
    return sourcesPane;
}

QWidget* MainWindow::buildArticlesPane() {
    auto* articlesPane = new QWidget(m_splitter);
    articlesPane->setMinimumWidth(340);
    auto* articlesLayout = new QVBoxLayout(articlesPane);
    articlesLayout->setContentsMargins(4, 6, 4, 6);
    articlesLayout->setSpacing(4);

    // Miniflux-specific segmented bar
    m_mfFilterBar = new QWidget(articlesPane);
    auto* mfBarLayout = new QHBoxLayout(m_mfFilterBar);
    mfBarLayout->setContentsMargins(0, 0, 0, 0);
    mfBarLayout->setSpacing(4);

    mfBarLayout->addWidget(new QLabel("Status:", m_mfFilterBar));
    m_mfStatusGroup = new QButtonGroup(this);
    m_mfStatusGroup->setExclusive(true);
    static const char* kMfStatusLabels[3] = {"All", "Unread", "Read"};
    for (int i = 0; i < 3; ++i) {
        auto* btn = new QPushButton(kMfStatusLabels[i], m_mfFilterBar);
        btn->setCheckable(true);
        btn->setChecked(i == m_mfStatusFilter);
        m_mfStatusGroup->addButton(btn, i);
        mfBarLayout->addWidget(btn);
        m_mfStatusBtns[i] = btn;
        connect(btn, &QPushButton::clicked, this, [this, i]() {
            m_mfStatusFilter = i;
            persistInt("state", "last_miniflux_status_filter", i);
            onMinifluxFilterChanged();
        });
    }
    m_mfStarredCheck = new QCheckBox("Sta&rred", m_mfFilterBar);
    connect(m_mfStarredCheck, &QCheckBox::toggled, this, &MainWindow::onMinifluxFilterChanged);
    mfBarLayout->addSpacing(8);
    mfBarLayout->addWidget(m_mfStarredCheck);
    mfBarLayout->addStretch();
    m_mfFilterBar->setVisible(false);
    articlesLayout->addWidget(m_mfFilterBar);

    // Filter + bulk actions row
    auto* filterRow = new QHBoxLayout();
    filterRow->setSpacing(4);
    m_filterEdit = new QLineEdit(articlesPane);
    m_filterEdit->setPlaceholderText("Filter emails… (Ctrl+F)");
    m_filterEdit->setClearButtonEnabled(true);
    connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_sourceFilters[m_activeSource] = text;
        m_articleProxy->setFilterString(text);
    });
    connect(m_filterEdit, &QLineEdit::returnPressed, this, [this]() {
        if (m_activeSource == 1) {
            fetchMinifluxEntries();
        }
    });

    m_selectAllBtn = new QPushButton("Select &All", articlesPane);
    m_selectAllBtn->setToolTip("Select all visible articles (Ctrl+A)");
    connect(m_selectAllBtn, &QPushButton::clicked, this, [this]() {
        m_articleModels[m_activeSource]->setRowsSelected(m_articleProxy->visibleSourceRows(), true);
    });

    m_selectNoneBtn = new QPushButton("Select &None", articlesPane);
    m_selectNoneBtn->setToolTip("Clear article selection");
    connect(m_selectNoneBtn, &QPushButton::clicked, this, [this]() {
        m_articleModels[m_activeSource]->setRowsSelected(m_articleProxy->visibleSourceRows(), false);
    });

    m_stageBtn = new QPushButton("Stage (0)", articlesPane);
    m_stageBtn->setIcon(QIcon::fromTheme("mail-forward"));
    m_stageBtn->setToolTip("Stage checked or highlighted articles into active book (Ctrl+Enter)");
    connect(m_stageBtn, &QPushButton::clicked, this, &MainWindow::stageSelectedOrHighlighted);

    filterRow->addWidget(m_filterEdit, 1);
    filterRow->addWidget(m_selectAllBtn);
    filterRow->addWidget(m_selectNoneBtn);
    filterRow->addWidget(m_stageBtn);
    articlesLayout->addLayout(filterRow);

    // Article Table
    m_articleView = new QTableView(articlesPane);
    m_articleView->setModel(m_articleProxy);
    m_articleView->verticalHeader()->setVisible(false);
    m_articleView->verticalHeader()->setDefaultSectionSize(24);
    m_articleView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_articleView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_articleView->setAlternatingRowColors(true);
    m_articleView->setShowGrid(false);
    m_articleView->setSortingEnabled(true);
    m_articleView->setWordWrap(false);
    m_articleView->setContextMenuPolicy(Qt::CustomContextMenu);
    m_articleView->horizontalHeader()->setSectionResizeMode(ArticleTableModel::TitleColumn, QHeaderView::Stretch);
    m_articleView->horizontalHeader()->setSectionResizeMode(ArticleTableModel::AuthorColumn, QHeaderView::Interactive);
    m_articleView->horizontalHeader()->setSectionResizeMode(ArticleTableModel::DateColumn, QHeaderView::ResizeToContents);
    m_articleView->setColumnWidth(ArticleTableModel::AuthorColumn, 150);
    m_articleView->installEventFilter(this);
    m_articleEmptyLabel = createViewportPlaceholder(m_articleView->viewport());
    connect(m_articleView, &QTableView::doubleClicked, this, &MainWindow::onArticleDoubleClicked);
    connect(m_articleView, &QTableView::customContextMenuRequested,
            this, &MainWindow::showArticleContextMenu);
    connect(m_articleView->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &MainWindow::updateStageButtonLabel);
    connect(m_articleProxy, &QAbstractItemModel::rowsInserted, this, &MainWindow::updateEmptyPlaceholders);
    connect(m_articleProxy, &QAbstractItemModel::rowsRemoved, this, &MainWindow::updateEmptyPlaceholders);
    connect(m_articleProxy, &QAbstractItemModel::modelReset, this, &MainWindow::updateEmptyPlaceholders);
    connect(m_articleProxy, &QAbstractItemModel::layoutChanged, this, &MainWindow::updateEmptyPlaceholders);
    articlesLayout->addWidget(m_articleView, 1);
    return articlesPane;
}

QWidget* MainWindow::buildQueuePane() {
    m_queuePane = new QWidget(m_splitter);
    m_queuePane->setMinimumWidth(260);
    auto* queueLayout = new QVBoxLayout(m_queuePane);
    queueLayout->setContentsMargins(4, 6, 6, 6);
    queueLayout->setSpacing(6);

    connect(m_queueToggleBtn, &QToolButton::toggled, this, &MainWindow::setQueueVisible);

    auto* chHdrRow = new QHBoxLayout();
    chHdrRow->setSpacing(2);
    m_chapterHeaderLabel = new QLabel("Chapters (0)", m_queuePane);
    QFont hdrFont = m_chapterHeaderLabel->font();
    hdrFont.setBold(true);
    m_chapterHeaderLabel->setFont(hdrFont);

    auto makeChBtn = [this](const char* iconName, const char* accessibleName, const char* tip) {
        auto* btn = new QToolButton(m_queuePane);
        btn->setText(accessibleName);
        btn->setAccessibleName(accessibleName);
        btn->setIcon(QIcon::fromTheme(iconName));
        btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
        btn->setToolTip(tip);
        btn->setAutoRaise(true);
        return btn;
    };
    m_chUpBtn = makeChBtn("go-up", "Move chapter up", "Move selected chapter up (Alt+Up)");
    m_chDownBtn = makeChBtn("go-down", "Move chapter down", "Move selected chapter down (Alt+Down)");
    m_chSortBtn = makeChBtn("view-sort-ascending", "Auto-sort chapters", "Auto-sort chapters by number or title");
    m_chReverseBtn = makeChBtn("object-flip-vertical", "Reverse chapter order", "Reverse chapter order");
    m_chRemoveBtn = makeChBtn("edit-delete", "Remove chapter", "Remove selected chapter (Del)");
    m_chClearBtn = makeChBtn("edit-clear-all", "Clear all chapters", "Clear all chapters");

    connect(m_chUpBtn, &QToolButton::clicked, this, [this]() { moveChapterByDelta(-1); });
    connect(m_chDownBtn, &QToolButton::clicked, this, [this]() { moveChapterByDelta(+1); });
    connect(m_chSortBtn, &QToolButton::clicked, this, &MainWindow::autoSortChapters);
    connect(m_chReverseBtn, &QToolButton::clicked, this, &MainWindow::reverseChapterOrder);
    connect(m_chRemoveBtn, &QToolButton::clicked, this, [this]() { deleteSelectedChapter(); });
    connect(m_chClearBtn, &QToolButton::clicked, this, &MainWindow::clearAllChaptersInteractive);

    chHdrRow->addWidget(m_chapterHeaderLabel, 1);
    chHdrRow->addWidget(m_chUpBtn);
    chHdrRow->addWidget(m_chDownBtn);
    chHdrRow->addWidget(m_chSortBtn);
    chHdrRow->addWidget(m_chReverseBtn);
    chHdrRow->addWidget(m_chRemoveBtn);
    chHdrRow->addWidget(m_chClearBtn);
    queueLayout->addLayout(chHdrRow);

    m_chapterList = new QListWidget(m_queuePane);
    m_chapterList->setDragDropMode(QAbstractItemView::InternalMove);
    m_chapterList->setDefaultDropAction(Qt::MoveAction);
    m_chapterList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_chapterList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_chapterList->setTextElideMode(Qt::ElideRight);
    m_chapterList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_chapterList->setAlternatingRowColors(true);
    m_chapterEmptyLabel = createViewportPlaceholder(m_chapterList->viewport());

    m_dragSyncTimer = new QTimer(this);
    m_dragSyncTimer->setSingleShot(true);
    connect(m_dragSyncTimer, &QTimer::timeout, this, &MainWindow::syncDraggedChapterOrder);

    auto scheduleDragSync = [this]() {
        if (!m_rebuildingChapters && m_chapterList->count() == static_cast<int>(m_chapters.size())) {
            m_dragSyncTimer->start(0);
        }
    };
    connect(m_chapterList->model(), &QAbstractItemModel::rowsMoved, this, scheduleDragSync);
    connect(m_chapterList->model(), &QAbstractItemModel::rowsRemoved, this, scheduleDragSync);
    connect(m_chapterList, &QListWidget::currentRowChanged, this, [this](int) {
        updateChapterButtonsState();
    });
    connect(m_chapterList->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &MainWindow::updateChapterButtonsState);
    connect(m_chapterList, &QListWidget::customContextMenuRequested,
            this, &MainWindow::showChapterContextMenu);
    queueLayout->addWidget(m_chapterList, 1);

    // Compact Build group
    auto* buildBox = new QGroupBox("Build EPUB", m_queuePane);
    auto* buildLayout = new QVBoxLayout(buildBox);
    buildLayout->setSpacing(6);

    auto* buildForm = new QFormLayout();
    buildForm->setContentsMargins(0, 0, 0, 0);
    buildForm->setSpacing(4);

    m_authorEdit = new QLineEdit(QString::fromStdString(m_config.get("epub", "author", "Unknown")), buildBox);
    m_publisherEdit = new QLineEdit(QString::fromStdString(m_config.get("epub", "publisher", "Endpaper")), buildBox);

    auto* outRow = new QHBoxLayout();
    outRow->setContentsMargins(0, 0, 0, 0);
    outRow->setSpacing(2);
    m_outputPathEdit = new QLineEdit(buildBox);
    m_outputPathEdit->setClearButtonEnabled(true);
    auto* browseOutBtn = new QToolButton(buildBox);
    browseOutBtn->setText("Browse");
    browseOutBtn->setAccessibleName("Browse output folder");
    browseOutBtn->setIcon(QIcon::fromTheme("folder-open"));
    browseOutBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    browseOutBtn->setToolTip("Choose output folder…");
    connect(browseOutBtn, &QToolButton::clicked, this, &MainWindow::browseBuildOutputFolder);
    outRow->addWidget(m_outputPathEdit, 1);
    outRow->addWidget(browseOutBtn);

    buildForm->addRow("Author:", m_authorEdit);
    buildForm->addRow("Publisher:", m_publisherEdit);
    buildForm->addRow("Output:", outRow);
    buildLayout->addLayout(buildForm);

    auto* optsGrid = new QGridLayout();
    optsGrid->setContentsMargins(0, 0, 0, 0);
    optsGrid->setHorizontalSpacing(12);
    optsGrid->setVerticalSpacing(2);
    m_simplifyCheck = new QCheckBox("&Simplify HTML", buildBox);
    m_simplifyCheck->setToolTip("Simplify HTML for e-ink reading");
    m_simplifyCheck->setChecked(m_config.get_bool("epub", "simplify", true));
    connect(m_simplifyCheck, &QCheckBox::toggled, this, [this](bool on) {
        m_config.set("epub", "simplify", on ? "true" : "false");
        m_config.save();
    });

    m_keepImagesCheck = new QCheckBox("Grayscale &images", buildBox);
    m_keepImagesCheck->setToolTip("Embed and optimize images as grayscale JPEGs");
    m_keepImagesCheck->setChecked(m_config.get_bool("epub", "keep_images", false));
    connect(m_keepImagesCheck, &QCheckBox::toggled, this, [this](bool on) {
        m_config.set("epub", "keep_images", on ? "true" : "false");
        m_config.save();
    });

    m_appendCheck = new QCheckBox("A&ppend", buildBox);
    m_appendCheck->setChecked(false);
    m_appendCheck->setToolTip("Append chapters to existing EPUB (this session only)");

    optsGrid->addWidget(m_simplifyCheck, 0, 0);
    optsGrid->addWidget(m_keepImagesCheck, 0, 1);
    optsGrid->addWidget(m_appendCheck, 1, 0);
    buildLayout->addLayout(optsGrid);

    m_buildBtn = new QPushButton("Build &EPUB (Ctrl+B)", buildBox);
    m_buildBtn->setIcon(QIcon::fromTheme("run-build"));
    m_buildBtn->setToolTip("Build EPUB from staged chapters (Ctrl+B)");
    connect(m_buildBtn, &QPushButton::clicked, this, &MainWindow::buildEpubAction);
    buildLayout->addWidget(m_buildBtn);

    queueLayout->addWidget(buildBox);
    return m_queuePane;
}

void MainWindow::buildMenuBar() {
    auto addAct = [this](QMenu* menu,
                         const QString& text,
                         const char* iconName,
                         const QList<QKeySequence>& shortcuts,
                         auto handler) -> QAction* {
        QAction* act = menu->addAction(QIcon::fromTheme(QString::fromLatin1(iconName)), text);
        if (!shortcuts.isEmpty()) {
            act->setShortcuts(shortcuts);
            act->setShortcutContext(Qt::WindowShortcut);
            addAction(act);
        }
        connect(act, &QAction::triggered, this, std::move(handler));
        return act;
    };

    auto* fileMenu = new QMenu("&File", this);
    m_actNewBook = addAct(fileMenu, "&New Book…", "document-new",
                          {QKeySequence(Qt::CTRL | Qt::Key_N)},
                          [this]() { createBookInteractive(); });
    m_actRefresh = addAct(fileMenu, "&Refresh Source", "view-refresh",
                          {QKeySequence(Qt::CTRL | Qt::Key_R), QKeySequence(Qt::Key_F5)},
                          [this]() { refreshCurrentSource(); });
    fileMenu->addSeparator();
    m_actBuild = addAct(fileMenu, "&Build EPUB", "run-build",
                        {QKeySequence(Qt::CTRL | Qt::Key_B)},
                        [this]() { buildEpubAction(); });
    m_actChooseOutput = addAct(fileMenu, "Choose &Output Folder…", "folder-open", {},
                               [this]() { browseBuildOutputFolder(); });
    fileMenu->addSeparator();
    m_actQuit = addAct(fileMenu, "&Quit", "application-exit",
                       {QKeySequence(Qt::CTRL | Qt::Key_Q)},
                       [this]() { close(); });

    auto* editMenu = new QMenu("&Edit", this);
    m_actFilter = addAct(editMenu, "&Filter Articles", "edit-find",
                         {QKeySequence::Find},
                         [this]() {
                             m_filterEdit->setFocus();
                             m_filterEdit->selectAll();
                         });
    editMenu->addSeparator();
    m_actSelectAll = addAct(editMenu, "Select &All Visible", "edit-select-all", {}, [this]() {
        m_articleModels[m_activeSource]->setRowsSelected(m_articleProxy->visibleSourceRows(), true);
    });
    m_actSelectNone = addAct(editMenu, "Select &None", "edit-select-none", {}, [this]() {
        m_articleModels[m_activeSource]->setRowsSelected(m_articleProxy->visibleSourceRows(), false);
    });
    m_actStage = addAct(editMenu, "&Stage Selected", "mail-forward",
                        {QKeySequence(Qt::CTRL | Qt::Key_Return), QKeySequence(Qt::CTRL | Qt::Key_Enter)},
                        [this]() { stageSelectedOrHighlighted(); });

    auto* viewMenu = new QMenu("&View", this);
    auto* sourceGroup = new QActionGroup(this);
    sourceGroup->setExclusive(true);
    struct SourceEntry {
        const char* label;
        const char* icon;
        QKeyCombination primary;
        Qt::Key fnKey;
    };
    static const SourceEntry kSourceEntries[3] = {
        {"&KMail", "mail-folder-inbox", Qt::CTRL | Qt::Key_1, Qt::Key_F1},
        {"&Miniflux", "view-web-browser-dom-tree", Qt::CTRL | Qt::Key_2, Qt::Key_F2},
        {"&RSS", "application-rss+xml", Qt::CTRL | Qt::Key_3, Qt::Key_F3},
    };
    for (int i = 0; i < 3; ++i) {
        QAction* srcAct = addAct(viewMenu, QString::fromLatin1(kSourceEntries[i].label),
                                 kSourceEntries[i].icon,
                                 {QKeySequence(kSourceEntries[i].primary), QKeySequence(kSourceEntries[i].fnKey)},
                                 [this, i]() { setActiveSource(i); });
        srcAct->setCheckable(true);
        srcAct->setChecked(i == m_activeSource);
        sourceGroup->addAction(srcAct);
        m_actSources[i] = srcAct;
    }
    viewMenu->addSeparator();
    m_actToggleQueue = viewMenu->addAction(
        QIcon::fromTheme(QStringLiteral("sidebar-collapse-right")),
        "Show Book &Queue Sidebar");
    m_actToggleQueue->setCheckable(true);
    m_actToggleQueue->setChecked(m_queuePane->isVisible());
    m_actToggleQueue->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Backslash), QKeySequence(Qt::Key_F4)});
    m_actToggleQueue->setShortcutContext(Qt::WindowShortcut);
    addAction(m_actToggleQueue);
    connect(m_actToggleQueue, &QAction::toggled, this, &MainWindow::setQueueVisible);

    viewMenu->addSeparator();
    m_actManageFolders = addAct(viewMenu, "Manage Visible KMail &Folders…", "view-filter", {},
                                [this]() { openFolderVisibilityDialog(); });

    auto* bookMenu = new QMenu("&Book", this);
    m_actChUp = addAct(bookMenu, "Move Chapter &Up", "go-up", {},
                       [this]() { moveChapterByDelta(-1); });
    m_actChDown = addAct(bookMenu, "Move Chapter &Down", "go-down", {},
                         [this]() { moveChapterByDelta(+1); });
    m_actChSort = addAct(bookMenu, "&Auto-Sort Chapters", "view-sort-ascending", {},
                         [this]() { autoSortChapters(); });
    m_actChReverse = addAct(bookMenu, "&Reverse Chapter Order", "object-flip-vertical", {},
                            [this]() { reverseChapterOrder(); });
    bookMenu->addSeparator();
    m_actChRemove = addAct(bookMenu, "Remove Selected &Chapter", "edit-delete", {},
                           [this]() { deleteSelectedChapter(); });
    m_actChClear = addAct(bookMenu, "&Clear All Chapters…", "edit-clear-all", {},
                          [this]() { clearAllChaptersInteractive(); });
    bookMenu->addSeparator();
    m_actDelBook = addAct(bookMenu, "&Delete Active Book…", "edit-delete", {},
                          [this]() { deleteActiveBookInteractive(); });

    QList<QKeySequence> settingsSeqs{QKeySequence(Qt::CTRL | Qt::Key_Comma)};
    for (const QKeySequence& seq : QKeySequence::keyBindings(QKeySequence::Preferences)) {
        if (!seq.isEmpty() && !settingsSeqs.contains(seq)) {
            settingsSeqs.append(seq);
        }
    }
    auto* settingsMenu = new QMenu("&Settings", this);
    m_actSettings = addAct(settingsMenu, "&Configure Endpaper…", "configure",
                           settingsSeqs,
                           [this]() { openSettings(); });

    auto* helpMenu = new QMenu("&Help", this);
    m_actShortcuts = addAct(helpMenu, "&Keyboard Shortcuts…", "configure-shortcuts", {},
                            [this]() { showShortcutsDialog(); });
    m_actAbout = addAct(helpMenu, "&About Endpaper", "help-about", {},
                        [this]() { showAboutDialog(); });

    QMenuBar* mb = menuBar();
    m_hasGlobalMenu = (mb->platformMenuBar() != nullptr);
    if (m_hasGlobalMenu) {
        mb->addMenu(fileMenu);
        mb->addMenu(editMenu);
        mb->addMenu(viewMenu);
        mb->addMenu(bookMenu);
        mb->addMenu(settingsMenu);
        mb->addMenu(helpMenu);
        if (m_menuBtnAction) m_menuBtnAction->setVisible(false);
    } else {
        mb->hide();
        m_hamburgerMenu = new QMenu(this);
        m_hamburgerMenu->addMenu(fileMenu);
        m_hamburgerMenu->addMenu(editMenu);
        m_hamburgerMenu->addMenu(viewMenu);
        m_hamburgerMenu->addMenu(bookMenu);
        m_hamburgerMenu->addSeparator();
        m_hamburgerMenu->addAction(m_actSettings);
        m_hamburgerMenu->addAction(m_actShortcuts);
        m_hamburgerMenu->addAction(m_actAbout);
        m_hamburgerMenu->addSeparator();
        m_hamburgerMenu->addAction(m_actQuit);
        m_menuBtn->setMenu(m_hamburgerMenu);
        if (m_menuBtnAction) m_menuBtnAction->setVisible(true);
    }
}

void MainWindow::setQueueVisible(bool visible) {
    if (m_queuePane) m_queuePane->setVisible(visible);
    if (m_queueToggleBtn) {
        QSignalBlocker block(m_queueToggleBtn);
        m_queueToggleBtn->setChecked(visible);
        m_queueToggleBtn->setIcon(QIcon::fromTheme(
            visible ? QStringLiteral("sidebar-collapse-right")
                    : QStringLiteral("sidebar-expand-right")));
    }
    if (m_actToggleQueue) {
        QSignalBlocker block(m_actToggleQueue);
        m_actToggleQueue->setChecked(visible);
    }
    if (rememberState() && !m_restoringUiState) {
        QSettings settings(
            QString::fromStdString((m_config.state_dir() / "qt_ui.ini").string()),
            QSettings::IniFormat);
        settings.setValue("window/queueVisible", visible);
    }
}

void MainWindow::restoreUiState() {
    m_restoringUiState = true;
    QSettings settings(
        QString::fromStdString((m_config.state_dir() / "qt_ui.ini").string()),
        QSettings::IniFormat);
    const QByteArray geom = settings.value("window/geometry").toByteArray();
    if (!geom.isEmpty()) {
        restoreGeometry(geom);
    }
    const QByteArray split = settings.value("window/splitter").toByteArray();
    if (!split.isEmpty() && m_splitter) {
        m_splitter->restoreState(split);
    }
    if (settings.contains("window/queueVisible")) {
        setQueueVisible(settings.value("window/queueVisible", true).toBool());
    }
    m_restoringUiState = false;
}

void MainWindow::saveUiState() {
    if (!rememberState()) return;
    QSettings settings(
        QString::fromStdString((m_config.state_dir() / "qt_ui.ini").string()),
        QSettings::IniFormat);
    settings.setValue("window/geometry", saveGeometry());
    if (m_splitter) {
        settings.setValue("window/splitter", m_splitter->saveState());
    }
    if (m_queuePane) {
        settings.setValue("window/queueVisible", m_queuePane->isVisible());
    }
    settings.sync();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    saveUiState();
    QMainWindow::closeEvent(event);
}

void MainWindow::showShortcutsDialog() {
    QMessageBox::information(
        this,
        "Keyboard Shortcuts",
        QStringLiteral(
            "<table>"
            "<tr><td><b>Ctrl+1–3</b> / <b>F1–F3</b></td><td>&nbsp;&nbsp;Switch source (KMail / Miniflux / RSS)</td></tr>"
            "<tr><td><b>Ctrl+F</b></td><td>&nbsp;&nbsp;Focus article filter</td></tr>"
            "<tr><td><b>Space</b></td><td>&nbsp;&nbsp;Toggle checkmark on selected articles</td></tr>"
            "<tr><td><b>Ctrl+A</b></td><td>&nbsp;&nbsp;Select all visible articles</td></tr>"
            "<tr><td><b>Ctrl+Enter</b></td><td>&nbsp;&nbsp;Stage checked or highlighted articles</td></tr>"
            "<tr><td><b>Ctrl+N</b></td><td>&nbsp;&nbsp;New book</td></tr>"
            "<tr><td><b>Ctrl+B</b></td><td>&nbsp;&nbsp;Build EPUB</td></tr>"
            "<tr><td><b>Ctrl+R</b> / <b>F5</b></td><td>&nbsp;&nbsp;Refresh current source</td></tr>"
            "<tr><td><b>Ctrl+\\</b> / <b>F4</b></td><td>&nbsp;&nbsp;Toggle Book Queue sidebar</td></tr>"
            "<tr><td><b>Alt+Up / Alt+Down</b></td><td>&nbsp;&nbsp;Move selected chapter up / down</td></tr>"
            "<tr><td><b>Del / Backspace</b></td><td>&nbsp;&nbsp;Remove selected chapter(s) or RSS feed</td></tr>"
            "<tr><td><b>Esc</b></td><td>&nbsp;&nbsp;Cancel busy operation / close RSS bar / clear filter</td></tr>"
            "<tr><td><b>Ctrl+,</b></td><td>&nbsp;&nbsp;Open Settings</td></tr>"
            "</table>"));
}

void MainWindow::showAboutDialog() {
    QString ver = QCoreApplication::applicationVersion().toHtmlEscaped();
    QString cfgPath = QString::fromStdString(m_config.config_file().string()).toHtmlEscaped();
    QString dbPath = QString::fromStdString(m_config.db_path().string()).toHtmlEscaped();
    QMessageBox::about(
        this,
        "About Endpaper",
        QString("<p><b>Endpaper %1</b></p>"
                "<p>Collect KMail emails, Miniflux entries, and RSS feeds into e-ink-friendly EPUB books.</p>"
                "<p>Config: <code>%2</code><br/>Database: <code>%3</code></p>")
            .arg(ver, cfgPath, dbPath));
}

void MainWindow::setupShortcuts() {
    // Widget-scoped shortcuts so Ctrl+A / Del / Alt+Arrows don't break QLineEdits
    auto* selectAllSc = new QShortcut(QKeySequence::SelectAll, m_articleView);
    selectAllSc->setContext(Qt::WidgetShortcut);
    connect(selectAllSc, &QShortcut::activated, this, [this]() {
        m_articleModels[m_activeSource]->setRowsSelected(m_articleProxy->visibleSourceRows(), true);
    });

    auto* chUpSc = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Up), m_chapterList);
    chUpSc->setContext(Qt::WidgetShortcut);
    connect(chUpSc, &QShortcut::activated, this, [this]() { moveChapterByDelta(-1); });

    auto* chDownSc = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Down), m_chapterList);
    chDownSc->setContext(Qt::WidgetShortcut);
    connect(chDownSc, &QShortcut::activated, this, [this]() { moveChapterByDelta(+1); });

    auto* chDelSc = new QShortcut(QKeySequence::Delete, m_chapterList);
    chDelSc->setContext(Qt::WidgetShortcut);
    connect(chDelSc, &QShortcut::activated, this, [this]() { deleteSelectedChapter(); });

    auto* chBkSc = new QShortcut(QKeySequence(Qt::Key_Backspace), m_chapterList);
    chBkSc->setContext(Qt::WidgetShortcut);
    connect(chBkSc, &QShortcut::activated, this, [this]() { deleteSelectedChapter(); });

    auto* rssDelSc = new QShortcut(QKeySequence::Delete, m_rssFeedList);
    rssDelSc->setContext(Qt::WidgetShortcut);
    connect(rssDelSc, &QShortcut::activated, this, &MainWindow::removeSelectedRssFeed);

    auto* escSc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escSc->setContext(Qt::WindowShortcut);
    connect(escSc, &QShortcut::activated, this, [this]() {
        if (m_busy) {
            cancelActiveOperation();
        } else if (m_rssAddWidget && m_rssAddWidget->isVisible()) {
            toggleRssAddBar(false);
        } else if (m_filterEdit && m_filterEdit->hasFocus() && !m_filterEdit->text().isEmpty()) {
            m_filterEdit->clear();
        }
    });
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (watched == m_articleView && ke->key() == Qt::Key_Space) {
            std::vector<int> sourceRows;
            const auto selected = m_articleView->selectionModel()->selectedRows(0);
            for (const QModelIndex& proxyIdx : selected) {
                sourceRows.push_back(m_articleProxy->mapToSource(proxyIdx).row());
            }
            if (sourceRows.empty() && m_articleView->currentIndex().isValid()) {
                sourceRows.push_back(m_articleProxy->mapToSource(m_articleView->currentIndex()).row());
            }
            m_articleModels[m_activeSource]->toggleRows(sourceRows);
            return true;
        }
        if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) && watched == m_kmailFolderTree) {
            if (QTreeWidgetItem* item = m_kmailFolderTree->currentItem()) {
                activateKMailFolderItem(item);
                return true;
            }
        }
        if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) &&
            (watched == m_mfCategoryList || watched == m_rssFeedList)) {
            auto* list = static_cast<QListWidget*>(watched);
            if (QListWidgetItem* item = list->currentItem()) {
                if (watched == m_mfCategoryList) {
                    m_lastMfCategoryId = item->data(Qt::UserRole).toLongLong();
                    persistInt64("state", "last_miniflux_category_id", m_lastMfCategoryId);
                    fetchMinifluxEntries();
                } else {
                    fetchRssEntries(item->data(Qt::UserRole).toLongLong());
                }
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

// ── State & Config Helpers ───────────────────────────────────────────────────

bool MainWindow::rememberState() const {
    return m_config.get_bool("general", "remember_state", true);
}

bool MainWindow::cacheMetadata() const {
    return m_config.get_bool("general", "cache_metadata", true);
}

bool MainWindow::autoFetchKMail() const {
    return m_config.get_bool("general", "auto_fetch_kmail", false);
}

bool MainWindow::autoFetchMiniflux() const {
    return m_config.get_bool("general", "auto_fetch_miniflux", false);
}

bool MainWindow::fuzzySearch() const {
    return m_config.get_bool("ui", "fuzzy_search", true);
}

void MainWindow::persistInt(const std::string& section, const std::string& key, int value) {
    if (!rememberState()) return;
    m_config.set(section, key, std::to_string(value));
    m_config.save();
}

void MainWindow::persistInt64(const std::string& section, const std::string& key, int64_t value) {
    if (!rememberState()) return;
    m_config.set(section, key, std::to_string(value));
    m_config.save();
}

void MainWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange) {
        applyStatusStyle();
        updateAkonadiFooter();
    }
}

void MainWindow::applyStatusStyle() {
    m_statusLabel->setStyleSheet(semanticColorStyle(palette(), m_statusIsError, false));
}

void MainWindow::setStatus(const QString& msg, bool isError) {
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(this, [this, msg, isError]() {
            if (!m_workers.is_shutting_down()) setStatus(msg, isError);
        }, Qt::QueuedConnection);
        return;
    }
    m_statusIsError = isError;
    m_statusLabel->setText(msg);
    applyStatusStyle();
}

std::shared_ptr<std::atomic<bool>> MainWindow::beginOperationCancelToken() {
    auto tok = std::make_shared<std::atomic<bool>>(false);
    m_opCancel = tok;
    return tok;
}

void MainWindow::cancelActiveOperation() {
    if (!m_busy || !m_opCancel) return;
    m_opCancel->store(true);
    if (m_cancelBtn) m_cancelBtn->setEnabled(false);
    setStatus("Canceling…");
}

void MainWindow::setBusy(bool busy) {
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(this, [this, busy]() {
            if (!m_workers.is_shutting_down()) setBusy(busy);
        }, Qt::QueuedConnection);
        return;
    }
    m_busy = busy;
    if (!busy) {
        m_opCancel.reset();
    }
    m_busyBar->setVisible(busy);
    if (m_cancelBtn) {
        m_cancelBtn->setVisible(busy);
        m_cancelBtn->setEnabled(busy);
    }
    m_manageFoldersBtn->setEnabled(!busy);
    m_refreshSourceBtn->setEnabled(!busy);
    m_rssToggleAddBtn->setEnabled(!busy);
    m_rssRemoveBtn->setEnabled(!busy && m_rssFeedList->currentItem() != nullptr);
    if (m_actRefresh) m_actRefresh->setEnabled(!busy);
    if (m_actManageFolders) m_actManageFolders->setEnabled(!busy && !m_allFolders.empty());
    if (m_actChooseOutput) m_actChooseOutput->setEnabled(!busy);
    if (m_actSelectAll) m_actSelectAll->setEnabled(!busy);
    if (m_actSelectNone) m_actSelectNone->setEnabled(!busy);
    updateBookControlsState();
    updateChapterButtonsState();
    updateStageButtonLabel();
}

void MainWindow::updateAkonadiFooter() {
    m_akonadiStatusLabel->setText(m_akonadiAvailable ? "Akonadi: Online" : "Akonadi: Offline");
    m_akonadiStatusLabel->setStyleSheet(
        semanticColorStyle(palette(), !m_akonadiAvailable, m_akonadiAvailable));
}

void MainWindow::updateEmptyPlaceholders() {
    int proxyCount = m_articleProxy->rowCount();
    int sourceCount = m_articleModels[m_activeSource]->rowCount();
    m_articleEmptyLabel->setVisible(proxyCount == 0);
    if (proxyCount == 0) {
        if (sourceCount > 0) {
            m_articleEmptyLabel->setText("No articles match the current filter");
        } else if (m_activeSource == 0) {
            m_articleEmptyLabel->setText("Select a KMail folder on the left to load emails");
        } else if (m_activeSource == 1) {
            m_articleEmptyLabel->setText("Select a Miniflux category on the left to load entries");
        } else {
            m_articleEmptyLabel->setText("Select an RSS feed on the left to load articles");
        }
    }

    if (m_mfEmptyLabel) {
        bool mfEmpty = (m_mfCategoryList->count() == 0);
        m_mfEmptyLabel->setVisible(mfEmpty);
        if (mfEmpty) {
            bool configured = !m_config.get("miniflux", "url", "").empty() &&
                              !m_config.get("miniflux", "token", "").empty();
            m_mfEmptyLabel->setText(
                configured
                    ? "Click Refresh to load\nMiniflux categories"
                    : "Configure Miniflux URL and token\nin Settings (Ctrl+,)");
        }
    }

    if (m_rssEmptyLabel) {
        bool rssEmpty = (m_rssFeedList->count() == 0);
        m_rssEmptyLabel->setVisible(rssEmpty);
        if (rssEmpty) {
            m_rssEmptyLabel->setText("No RSS feeds saved\nClick Add Feed below to subscribe");
        }
    }

    bool noChapters = m_chapters.empty();
    m_chapterEmptyLabel->setVisible(noChapters);
    if (noChapters) {
        m_chapterEmptyLabel->setText(
            m_selectedBookId == -1
                ? "Create or select a book in the toolbar to stage chapters"
                : "No chapters staged\nDouble-click an article or press Ctrl+Enter");
    }
}

bool MainWindow::confirmDestructive(const QString& title, const QString& text, const QString& actionLabel) {
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::NoButton, this);
    QPushButton* actionBtn = box.addButton(actionLabel, QMessageBox::DestructiveRole);
    QPushButton* cancelBtn = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(cancelBtn);
    box.exec();
    return box.clickedButton() == actionBtn;
}

QString MainWindow::currentBookTitle() const {
    for (const auto& b : m_books) {
        if (b.id == m_selectedBookId) {
            return QString::fromStdString(b.title);
        }
    }
    return {};
}

// ── Source Switching & Cached Lists ──────────────────────────────────────────

void MainWindow::setActiveSource(int index) {
    m_activeSource = std::clamp(index, 0, 2);
    if (m_sourceBtns[m_activeSource]) {
        m_sourceBtns[m_activeSource]->setChecked(true);
    }
    if (m_actSources[m_activeSource]) {
        m_actSources[m_activeSource]->setChecked(true);
    }
    m_sourceStack->setCurrentIndex(m_activeSource);
    m_mfFilterBar->setVisible(m_activeSource == 1);
    m_manageFoldersBtn->setVisible(m_activeSource == 0);

    static const char* kHeaders[3] = {"KMail Folders", "Miniflux Categories", "RSS Feeds"};
    m_sourceHeaderLabel->setText(kHeaders[m_activeSource]);

    static const char* kFilterPlaceholders[3] = {
        "Filter emails… (Ctrl+F)",
        "Filter or press Enter to search Miniflux… (Ctrl+F)",
        "Filter RSS articles… (Ctrl+F)",
    };
    m_filterEdit->setPlaceholderText(kFilterPlaceholders[m_activeSource]);

    m_articleProxy->setSourceModel(m_articleModels[m_activeSource]);
    m_articleView->horizontalHeader()->setSectionResizeMode(ArticleTableModel::TitleColumn, QHeaderView::Stretch);
    m_articleView->horizontalHeader()->setSectionResizeMode(ArticleTableModel::AuthorColumn, QHeaderView::Interactive);
    m_articleView->horizontalHeader()->setSectionResizeMode(ArticleTableModel::DateColumn, QHeaderView::ResizeToContents);

    {
        QSignalBlocker block(m_filterEdit);
        m_filterEdit->setText(m_sourceFilters[m_activeSource]);
    }
    m_articleProxy->setFilterString(m_sourceFilters[m_activeSource]);

    updateStageButtonLabel();
    updateEmptyPlaceholders();
    persistInt("state", "last_page_index", m_activeSource);
    maybeAutoFetchActiveSource();
}

void MainWindow::maybeAutoFetchActiveSource() {
    if (m_busy) return;
    if (m_activeSource == 0 && !m_kmailAutoFetched && autoFetchKMail() && m_akonadiAvailable) {
        m_kmailAutoFetched = true;
        fetchFolders();
    } else if (m_activeSource == 1 && !m_minifluxAutoFetched && autoFetchMiniflux()) {
        if (!m_config.get("miniflux", "url", "").empty()) {
            m_minifluxAutoFetched = true;
            fetchMinifluxCategories();
        }
    }
}

void MainWindow::loadCachedMetadata() {
    if (cacheMetadata()) {
        setFolders(m_db.load_folder_cache());
        auto cats = m_db.load_category_cache();
        if (!cats.empty()) {
            loadCategoriesIntoList(with_all_category(cats));
        }
    } else {
        rebuildKMailFolderTree();
    }
}

void MainWindow::reloadKMailFolders() {
    m_folderPrefs = m_db.load_folder_prefs();
    setFolders(m_db.load_folder_cache());
}

void MainWindow::setFolders(std::vector<FolderInfo> folders) {
    m_allFolders = std::move(folders);
    populate_folder_paths(m_allFolders);
    if (m_actManageFolders) m_actManageFolders->setEnabled(!m_busy && !m_allFolders.empty());
    rebuildKMailFolderTree();
}

void MainWindow::setFolderPinned(int64_t collectionId, bool pinned) {
    m_db.set_folder_pinned(collectionId, pinned);
    m_folderPrefs = m_db.load_folder_prefs();
    rebuildKMailFolderTree();
}

void MainWindow::hideFolderSubtree(int64_t collectionId) {
    auto ids = collect_folder_subtree_ids(collectionId, m_allFolders);
    m_db.set_folders_hidden(ids, true);
    m_folderPrefs = m_db.load_folder_prefs();
    rebuildKMailFolderTree();
}

void MainWindow::rebuildKMailFolderTree() {
    m_rebuildingFolders = true;
    m_kmailFolderTree->clear();

    std::unordered_map<int64_t, const FolderInfo*> byId;
    byId.reserve(m_allFolders.size());
    for (const auto& f : m_allFolders) {
        byId.emplace(f.collection_id, &f);
    }

    QTreeWidgetItem* currentMatch = nullptr;

    // 1. Pinned section at top
    std::vector<const FolderInfo*> pinnedFolders;
    for (const auto& f : m_allFolders) {
        if (m_folderPrefs.pinned.count(f.collection_id) &&
            !is_folder_hidden(f.collection_id, byId, m_folderPrefs.hidden)) {
            pinnedFolders.push_back(&f);
        }
    }
    if (!pinnedFolders.empty()) {
        auto* pinnedRoot = new QTreeWidgetItem(m_kmailFolderTree);
        pinnedRoot->setText(0, "Pinned");
        pinnedRoot->setIcon(0, QIcon::fromTheme(QStringLiteral("pin")));
        QFont boldFont = pinnedRoot->font(0);
        boldFont.setBold(true);
        pinnedRoot->setFont(0, boldFont);
        pinnedRoot->setData(0, Qt::UserRole, static_cast<qint64>(-2));
        pinnedRoot->setData(0, Qt::UserRole + 1, false);

        for (const FolderInfo* f : pinnedFolders) {
            auto* child = new QTreeWidgetItem(pinnedRoot);
            QString label = f->name.empty()
                ? QString::fromStdString(f->full_path)
                : QString::fromStdString(f->name);
            std::string acct = folder_account_name(f->collection_id, byId);
            if (!acct.empty()) {
                label += QString(" (%1)").arg(QString::fromStdString(acct));
            }
            child->setText(0, label);
            child->setToolTip(0, QString::fromStdString(f->full_path));
            child->setIcon(0, iconForFolder(f->name, false));
            child->setData(0, Qt::UserRole, static_cast<qint64>(f->collection_id));
            child->setData(0, Qt::UserRole + 1, true);
            if (f->collection_id == m_lastKMailCollectionId) {
                currentMatch = child;
            }
        }
        pinnedRoot->setExpanded(true);
    }

    // 2. Determine ancestor chain to auto-expand for last active non-pinned folder
    std::unordered_set<int64_t> autoExpandIds;
    if (m_lastKMailCollectionId != -1 &&
        !is_folder_hidden(m_lastKMailCollectionId, byId, m_folderPrefs.hidden) &&
        !m_folderPrefs.pinned.count(m_lastKMailCollectionId)) {
        auto it = byId.find(m_lastKMailCollectionId);
        if (it != byId.end()) {
            int64_t cur = it->second->parent_id;
            for (int depth = 0; depth < 32 && cur != -1; ++depth) {
                autoExpandIds.insert(cur);
                auto pit = byId.find(cur);
                if (pit == byId.end()) break;
                cur = pit->second->parent_id;
            }
        }
    }

    // 3. Build account/folder hierarchy (roots start collapsed unless active or user-expanded)
    std::unordered_map<int64_t, std::vector<const FolderInfo*>> childrenMap;
    std::vector<const FolderInfo*> roots;
    for (const auto& f : m_allFolders) {
        if (is_folder_hidden(f.collection_id, byId, m_folderPrefs.hidden)) continue;
        if (f.parent_id == -1 || f.parent_id == f.collection_id || byId.find(f.parent_id) == byId.end()) {
            roots.push_back(&f);
        } else {
            childrenMap[f.parent_id].push_back(&f);
        }
    }

    std::function<QTreeWidgetItem*(const FolderInfo*, QTreeWidgetItem*, bool)> addNode;
    addNode = [&](const FolderInfo* info, QTreeWidgetItem* parentItem, bool isRoot) -> QTreeWidgetItem* {
        auto* item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(m_kmailFolderTree);
        QString label = info->name.empty()
            ? QString::fromStdString(info->full_path)
            : QString::fromStdString(info->name);
        item->setText(0, label);
        item->setToolTip(0, QString::fromStdString(info->full_path));
        item->setIcon(0, iconForFolder(info->name, isRoot));
        item->setData(0, Qt::UserRole, static_cast<qint64>(info->collection_id));
        item->setData(0, Qt::UserRole + 1, false);
        if (isRoot) {
            QFont f = item->font(0);
            f.setBold(true);
            item->setFont(0, f);
        }
        if (info->collection_id == m_lastKMailCollectionId && !currentMatch) {
            currentMatch = item;
        }
        if (auto cit = childrenMap.find(info->collection_id); cit != childrenMap.end()) {
            for (const FolderInfo* ch : cit->second) {
                addNode(ch, item, false);
            }
        }
        bool expanded = m_expandedFolders.count(info->collection_id) > 0 ||
                        autoExpandIds.count(info->collection_id) > 0;
        item->setExpanded(expanded);
        return item;
    };

    for (const FolderInfo* root : roots) {
        addNode(root, nullptr, true);
    }

    if (currentMatch) {
        m_kmailFolderTree->setCurrentItem(currentMatch);
    }

    bool empty = (m_kmailFolderTree->topLevelItemCount() == 0);
    m_kmailEmptyLabel->setVisible(empty);
    if (empty) {
        m_kmailEmptyLabel->setText(
            m_allFolders.empty()
                ? "Click Refresh to load KMail folders"
                : "No KMail folders visible\nClick Manage Folders to show folders");
    }
    m_rebuildingFolders = false;
}

void MainWindow::activateKMailFolderItem(QTreeWidgetItem* item) {
    if (!item) return;
    int64_t cid = item->data(0, Qt::UserRole).toLongLong();
    if (cid == -2 || (item->parent() == nullptr && item->childCount() > 0 && !item->data(0, Qt::UserRole + 1).toBool())) {
        item->setExpanded(!item->isExpanded());
        return;
    }
    fetchEmails(cid);
}

void MainWindow::openFolderVisibilityDialog() {
    if (m_allFolders.empty()) {
        setStatus("Fetch KMail folders first to configure visibility.", false);
        return;
    }
    FolderVisibilityDialog dlg(m_db, m_allFolders, this);
    if (dlg.exec() == QDialog::Accepted) {
        m_folderPrefs = m_db.load_folder_prefs();
        rebuildKMailFolderTree();
        setStatus("Updated visible KMail folders.");
    }
}

void MainWindow::showKMailFolderContextMenu(const QPoint& pos) {
    QMenu menu(this);
    QTreeWidgetItem* item = m_kmailFolderTree->itemAt(pos);

    if (item) {
        int64_t cid = item->data(0, Qt::UserRole).toLongLong();
        bool isAccountRoot = (item->parent() == nullptr && cid != -2 && !item->data(0, Qt::UserRole + 1).toBool());

        if (isAccountRoot) {
            if (item->childCount() > 0) {
                QAction* toggleExpand = menu.addAction(item->isExpanded() ? "Collapse Account" : "Expand Account");
                connect(toggleExpand, &QAction::triggered, this, [item]() {
                    item->setExpanded(!item->isExpanded());
                });
            }
            QAction* hideAcct = menu.addAction(QIcon::fromTheme(QStringLiteral("view-hidden")), "Hide Account");
            connect(hideAcct, &QAction::triggered, this, [this, cid]() { hideFolderSubtree(cid); });
            menu.addSeparator();
        } else if (cid > 0) {
            bool isPinned = m_folderPrefs.pinned.count(cid) > 0;
            QAction* pinAct = menu.addAction(
                QIcon::fromTheme(QStringLiteral("pin")),
                isPinned ? "Unpin from Top" : "Pin to Top");
            connect(pinAct, &QAction::triggered, this, [this, cid, isPinned]() {
                setFolderPinned(cid, !isPinned);
            });
            QAction* hideAct = menu.addAction(QIcon::fromTheme(QStringLiteral("view-hidden")), "Hide Folder");
            connect(hideAct, &QAction::triggered, this, [this, cid]() { hideFolderSubtree(cid); });
            menu.addSeparator();
        }
    }

    QAction* manageAct = menu.addAction(QIcon::fromTheme(QStringLiteral("view-filter")), "Manage Visible Folders…");
    manageAct->setEnabled(!m_allFolders.empty());
    connect(manageAct, &QAction::triggered, this, &MainWindow::openFolderVisibilityDialog);

    menu.exec(m_kmailFolderTree->viewport()->mapToGlobal(pos));
}

void MainWindow::loadCategoriesIntoList(const std::vector<MinifluxCategory>& categories) {
    m_mfCategoryList->clear();
    int matchRow = 0;
    for (int i = 0; i < static_cast<int>(categories.size()); ++i) {
        const auto& c = categories[static_cast<size_t>(i)];
        QString label = QString::fromStdString(c.title);
        if (c.unread_count > 0) label += QString(" (%1)").arg(c.unread_count);
        auto* item = new QListWidgetItem(label, m_mfCategoryList);
        item->setData(Qt::UserRole, static_cast<qint64>(c.id));
        if (c.id == m_lastMfCategoryId) matchRow = i;
    }
    if (m_mfCategoryList->count() > 0) m_mfCategoryList->setCurrentRow(matchRow);
    updateEmptyPlaceholders();
}

void MainWindow::loadRssFeedsIntoList() {
    m_rssFeeds = m_db.list_rss_feeds();
    m_rssFeedList->clear();
    int matchRow = -1;
    for (int i = 0; i < static_cast<int>(m_rssFeeds.size()); ++i) {
        const auto& f = m_rssFeeds[static_cast<size_t>(i)];
        auto* item = new QListWidgetItem(QString::fromStdString(f.title), m_rssFeedList);
        item->setData(Qt::UserRole, static_cast<qint64>(f.id));
        item->setToolTip(QString::fromStdString(f.url));
        if (f.id == m_lastRssFeedId) matchRow = i;
    }
    if (matchRow >= 0) m_rssFeedList->setCurrentRow(matchRow);
    else if (m_rssFeedList->count() > 0) m_rssFeedList->setCurrentRow(0);
    m_rssRemoveBtn->setEnabled(!m_busy && m_rssFeedList->currentItem() != nullptr);
    updateEmptyPlaceholders();
}

void MainWindow::refreshCurrentSource() {
    if (m_busy) return;
    if (m_activeSource == 0) {
        fetchFolders();
    } else if (m_activeSource == 1) {
        fetchMinifluxCategories();
    } else {
        if (QListWidgetItem* item = m_rssFeedList->currentItem()) {
            fetchRssEntries(item->data(Qt::UserRole).toLongLong());
        } else {
            loadRssFeedsIntoList();
        }
    }
}

// ── Fetch Workers ────────────────────────────────────────────────────────────

void MainWindow::fetchFolders() {
    if (m_busy) return;
    m_akonadiAvailable = m_fetcher.is_available();
    updateAkonadiFooter();
    if (!m_akonadiAvailable) {
        setStatus("Akonadi server not running.", true);
        return;
    }

    setBusy(true);
    setStatus("Fetching KMail folders…");
    auto cancelFlag = beginOperationCancelToken();
    auto fut = std::make_shared<std::future<std::vector<FolderInfo>>>(m_fetcher.fetch_folders());
    bool shouldCache = cacheMetadata();

    m_workers.launch([this, fut, shouldCache, cancelFlag]() {
        try {
            auto folders = fut->get();
            if (m_workers.is_shutting_down()) return;
            if (cancelFlag->load()) {
                setStatus("Canceled.", false);
                setBusy(false);
                return;
            }
            if (shouldCache) m_db.save_folder_cache(folders);

            QMetaObject::invokeMethod(this, [this, folders = std::move(folders), cancelFlag]() mutable {
                if (m_workers.is_shutting_down()) return;
                if (cancelFlag->load()) {
                    setStatus("Canceled.", false);
                    setBusy(false);
                    return;
                }
                size_t n = folders.size();
                setFolders(std::move(folders));
                setStatus(QString("Loaded %1 KMail folders").arg(n));
                setBusy(false);
            }, Qt::QueuedConnection);
        } catch (const std::exception& e) {
            if (cancelFlag->load()) {
                setStatus("Canceled.", false);
            } else {
                setStatus(QString::fromStdString(e.what()), true);
            }
            setBusy(false);
        } catch (...) {
            setStatus(cancelFlag->load() ? QStringLiteral("Canceled.") : QStringLiteral("Error fetching KMail folders."),
                      !cancelFlag->load());
            setBusy(false);
        }
    });
}

void MainWindow::fetchEmails(int64_t collectionId) {
    if (m_busy || collectionId < 0) return;
    m_akonadiAvailable = m_fetcher.is_available();
    updateAkonadiFooter();
    if (!m_akonadiAvailable) {
        setStatus("Akonadi server not running.", true);
        return;
    }

    m_lastKMailCollectionId = collectionId;
    persistInt64("state", "last_kmail_collection_id", collectionId);

    setBusy(true);
    setStatus("Fetching emails…");
    auto cancelFlag = beginOperationCancelToken();
    auto fut = std::make_shared<std::future<std::vector<EmailItem>>>(m_fetcher.fetch_emails(collectionId));

    m_workers.launch([this, fut, cancelFlag]() {
        try {
            auto emails = fut->get();
            if (m_workers.is_shutting_down()) return;
            if (cancelFlag->load()) {
                setStatus("Canceled.", false);
                setBusy(false);
                return;
            }

            std::vector<ArticleRow> rows;
            rows.reserve(emails.size());
            for (auto& em : emails) {
                rows.push_back(ArticleRow{
                    em.akonadi_id, std::move(em.subject), std::move(em.sender),
                    std::move(em.date), "", std::move(em.html_body), false
                });
            }

            QMetaObject::invokeMethod(this, [this, rows = std::move(rows), cancelFlag]() mutable {
                if (m_workers.is_shutting_down()) return;
                if (cancelFlag->load()) {
                    setStatus("Canceled.", false);
                    setBusy(false);
                    return;
                }
                size_t n = rows.size();
                m_articleModels[0]->setArticles(std::move(rows));
                setStatus(QString("Loaded %1 emails").arg(n));
                setBusy(false);
            }, Qt::QueuedConnection);
        } catch (const std::exception& e) {
            setStatus(cancelFlag->load() ? QStringLiteral("Canceled.") : QString::fromStdString(e.what()),
                      !cancelFlag->load());
            setBusy(false);
        } catch (...) {
            setStatus(cancelFlag->load() ? QStringLiteral("Canceled.") : QStringLiteral("Error fetching emails."),
                      !cancelFlag->load());
            setBusy(false);
        }
    });
}

void MainWindow::fetchMinifluxCategories() {
    if (m_busy) return;
    std::string url = m_config.get("miniflux", "url", "");
    std::string token = m_config.get("miniflux", "token", "");
    if (url.empty() || token.empty()) {
        setStatus("Configure Miniflux URL and token in Settings (Ctrl+,).", true);
        return;
    }
    m_minifluxFetcher.set_credentials(url, token);

    setBusy(true);
    setStatus("Fetching Miniflux categories…");
    bool shouldCache = cacheMetadata();
    auto cancelFlag = beginOperationCancelToken();

    m_workers.launch([this, shouldCache, cancelFlag]() {
        try {
            auto cats = m_minifluxFetcher.fetch_categories(cancelFlag.get()).get();
            if (m_workers.is_shutting_down()) return;
            if (cancelFlag->load()) {
                setStatus("Canceled.", false);
                setBusy(false);
                return;
            }
            if (shouldCache) m_db.save_category_cache(cats);

            auto wrapped = with_all_category(cats);
            QMetaObject::invokeMethod(this, [this, wrapped = std::move(wrapped), rawCount = cats.size(), cancelFlag]() {
                if (m_workers.is_shutting_down()) return;
                if (cancelFlag->load()) {
                    setStatus("Canceled.", false);
                    setBusy(false);
                    return;
                }
                loadCategoriesIntoList(wrapped);
                setStatus(QString("Loaded %1 Miniflux categories").arg(rawCount));
                setBusy(false);
            }, Qt::QueuedConnection);
        } catch (const std::exception& e) {
            setStatus(cancelFlag->load() ? QStringLiteral("Canceled.") : QString::fromStdString(e.what()),
                      !cancelFlag->load());
            setBusy(false);
        } catch (...) {
            setStatus(cancelFlag->load() ? QStringLiteral("Canceled.") : QStringLiteral("Error fetching Miniflux categories."),
                      !cancelFlag->load());
            setBusy(false);
        }
    });
}

void MainWindow::onMinifluxFilterChanged() {
    if (m_config.get("miniflux", "url", "").empty()) return;
    fetchMinifluxEntries();
}

void MainWindow::fetchMinifluxEntries() {
    if (m_busy) return;
    std::string url = m_config.get("miniflux", "url", "");
    std::string token = m_config.get("miniflux", "token", "");
    if (url.empty() || token.empty()) {
        setStatus("Configure Miniflux URL and token in Settings (Ctrl+,).", true);
        return;
    }
    m_minifluxFetcher.set_credentials(url, token);

    MinifluxFetcher::FetchParams params;
    params.category_id = m_lastMfCategoryId;
    if (m_mfStatusFilter == 1) params.status = "unread";
    else if (m_mfStatusFilter == 2) params.status = "read";
    params.starred = m_mfStarredCheck->isChecked();
    params.search = m_sourceFilters[1].trimmed().toStdString();

    setBusy(true);
    setStatus("Fetching Miniflux entries…");
    auto cancelFlag = beginOperationCancelToken();

    m_workers.launch([this, params, cancelFlag]() {
        try {
            auto entries = m_minifluxFetcher.fetch_entries(params, cancelFlag.get()).get();
            if (m_workers.is_shutting_down()) return;
            if (cancelFlag->load()) {
                setStatus("Canceled.", false);
                setBusy(false);
                return;
            }

            std::vector<ArticleRow> rows;
            rows.reserve(entries.size());
            for (auto& en : entries) {
                rows.push_back(ArticleRow{
                    en.id, std::move(en.title), std::move(en.author),
                    std::move(en.published_at), std::move(en.url), std::move(en.content), false
                });
            }

            QMetaObject::invokeMethod(this, [this, rows = std::move(rows), cancelFlag]() mutable {
                if (m_workers.is_shutting_down()) return;
                if (cancelFlag->load()) {
                    setStatus("Canceled.", false);
                    setBusy(false);
                    return;
                }
                size_t n = rows.size();
                m_articleModels[1]->setArticles(std::move(rows));
                setStatus(QString("Loaded %1 Miniflux entries").arg(n));
                setBusy(false);
            }, Qt::QueuedConnection);
        } catch (const std::exception& e) {
            setStatus(cancelFlag->load() ? QStringLiteral("Canceled.") : QString::fromStdString(e.what()),
                      !cancelFlag->load());
            setBusy(false);
        } catch (...) {
            setStatus(cancelFlag->load() ? QStringLiteral("Canceled.") : QStringLiteral("Error fetching Miniflux entries."),
                      !cancelFlag->load());
            setBusy(false);
        }
    });
}

void MainWindow::fetchRssEntries(int64_t feedId) {
    if (m_busy || feedId <= 0) return;

    std::string url;
    std::string title;
    for (const auto& f : m_rssFeeds) {
        if (f.id == feedId) {
            url = f.url;
            title = f.title;
            break;
        }
    }
    if (url.empty()) return;

    m_lastRssFeedId = feedId;
    persistInt64("state", "last_rss_feed_id", feedId);

    size_t maxItems = static_cast<size_t>(std::max(0, m_config.get_int("rss", "max_articles", 50)));
    setBusy(true);
    setStatus(QString("Fetching RSS: %1…").arg(QString::fromStdString(title)));
    auto cancelFlag = beginOperationCancelToken();

    m_workers.launch([this, url, maxItems, cancelFlag]() {
        try {
            auto entries = m_rssFetcher.fetch_items(url, maxItems, cancelFlag.get()).get();
            if (m_workers.is_shutting_down()) return;
            if (cancelFlag->load()) {
                setStatus("Canceled.", false);
                setBusy(false);
                return;
            }

            std::vector<ArticleRow> rows;
            rows.reserve(entries.size());
            for (auto& e : entries) {
                rows.push_back(ArticleRow{
                    0, std::move(e.title), std::move(e.author),
                    std::move(e.date), std::move(e.link), std::move(e.content_html), false
                });
            }

            QMetaObject::invokeMethod(this, [this, rows = std::move(rows), cancelFlag]() mutable {
                if (m_workers.is_shutting_down()) return;
                if (cancelFlag->load()) {
                    setStatus("Canceled.", false);
                    setBusy(false);
                    return;
                }
                size_t n = rows.size();
                m_articleModels[2]->setArticles(std::move(rows));
                setStatus(QString("Loaded %1 RSS articles").arg(n));
                setBusy(false);
            }, Qt::QueuedConnection);
        } catch (const std::exception& e) {
            setStatus(cancelFlag->load() ? QStringLiteral("Canceled.") : QString::fromStdString(e.what()),
                      !cancelFlag->load());
            setBusy(false);
        } catch (...) {
            setStatus(cancelFlag->load() ? QStringLiteral("Canceled.") : QStringLiteral("Error fetching RSS entries."),
                      !cancelFlag->load());
            setBusy(false);
        }
    });
}

// ── RSS Feed Management ──────────────────────────────────────────────────────

void MainWindow::toggleRssAddBar(bool visible) {
    m_rssToggleAddBtn->setChecked(visible);
    m_rssAddWidget->setVisible(visible);
    if (visible) {
        m_rssTitleEdit->clear();
        m_rssUrlEdit->clear();
        m_rssTitleEdit->setFocus();
    }
}

void MainWindow::submitRssFeed() {
    if (m_busy) return;
    QString title = m_rssTitleEdit->text().trimmed();
    QString url = m_rssUrlEdit->text().trimmed();
    if (title.isEmpty() || url.isEmpty()) {
        setStatus("Feed title and URL are required.", true);
        return;
    }
    if (!m_db.add_rss_feed(title.toStdString(), url.toStdString())) {
        setStatus("RSS feed already exists: " + url, true);
        return;
    }
    toggleRssAddBar(false);
    loadRssFeedsIntoList();
    setStatus("Added RSS feed: " + title);
}

void MainWindow::removeSelectedRssFeed() {
    if (m_busy) return;
    QListWidgetItem* item = m_rssFeedList->currentItem();
    if (!item) return;

    int64_t feedId = item->data(Qt::UserRole).toLongLong();
    if (!confirmDestructive(
            "Remove RSS Feed",
            QString("Remove \"%1\" from your saved feeds?").arg(item->text()),
            "Remove Feed")) {
        return;
    }

    m_db.delete_rss_feed(feedId);
    if (m_lastRssFeedId == feedId) {
        m_lastRssFeedId = -1;
        persistInt64("state", "last_rss_feed_id", -1);
        m_articleModels[2]->clear();
    }
    loadRssFeedsIntoList();
    setStatus("Removed RSS feed.");
}

// ── Staging ──────────────────────────────────────────────────────────────────

void MainWindow::updateStageButtonLabel() {
    int checkedCount = m_articleModels[m_activeSource]->selectedCount();
    int highlightedCount = (m_articleView->selectionModel())
        ? static_cast<int>(m_articleView->selectionModel()->selectedRows(0).size())
        : 0;
    int effectiveCount = (checkedCount > 0) ? checkedCount : highlightedCount;
    m_stageBtn->setText(QString("Stage (%1)").arg(effectiveCount));
    bool enabled = !m_busy && m_selectedBookId != -1 && effectiveCount > 0;
    m_stageBtn->setEnabled(enabled);
    if (m_actStage) m_actStage->setEnabled(enabled);
}

void MainWindow::showArticleContextMenu(const QPoint& pos) {
    QMenu menu(this);
    QModelIndex clicked = m_articleView->indexAt(pos);
    if (clicked.isValid() && m_articleView->selectionModel() &&
        !m_articleView->selectionModel()->isRowSelected(clicked.row(), QModelIndex())) {
        m_articleView->selectRow(clicked.row());
    }

    int checkedCount = m_articleModels[m_activeSource]->selectedCount();
    int highlightedCount = (m_articleView->selectionModel())
        ? static_cast<int>(m_articleView->selectionModel()->selectedRows(0).size())
        : 0;
    int effectiveCount = (checkedCount > 0) ? checkedCount : highlightedCount;

    QAction* stageAct = menu.addAction(
        QIcon::fromTheme(QStringLiteral("mail-forward")),
        QString("Stage (%1)").arg(effectiveCount));
    stageAct->setEnabled(!m_busy && m_selectedBookId != -1 && effectiveCount > 0);
    connect(stageAct, &QAction::triggered, this, &MainWindow::stageSelectedOrHighlighted);

    QAction* toggleAct = menu.addAction("Toggle Checkmark");
    toggleAct->setEnabled(!m_busy && (highlightedCount > 0 || m_articleView->currentIndex().isValid()));
    connect(toggleAct, &QAction::triggered, this, [this]() {
        std::vector<int> sourceRows;
        if (m_articleView->selectionModel()) {
            const auto selected = m_articleView->selectionModel()->selectedRows(0);
            for (const QModelIndex& proxyIdx : selected) {
                sourceRows.push_back(m_articleProxy->mapToSource(proxyIdx).row());
            }
        }
        if (sourceRows.empty() && m_articleView->currentIndex().isValid()) {
            sourceRows.push_back(m_articleProxy->mapToSource(m_articleView->currentIndex()).row());
        }
        m_articleModels[m_activeSource]->toggleRows(sourceRows);
    });

    QString articleUrl;
    QModelIndex targetIdx = clicked.isValid() ? clicked : m_articleView->currentIndex();
    if (targetIdx.isValid()) {
        int sourceRow = m_articleProxy->mapToSource(targetIdx).row();
        if (const ArticleRow* row = m_articleModels[m_activeSource]->rowAt(sourceRow)) {
            QString u = QString::fromStdString(row->url).trimmed();
            if (u.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) ||
                u.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
                articleUrl = u;
            }
        }
    }

    if (!articleUrl.isEmpty()) {
        menu.addSeparator();
        QAction* openUrlAct = menu.addAction(
            QIcon::fromTheme(QStringLiteral("internet-web-browser")),
            "Open in Browser");
        connect(openUrlAct, &QAction::triggered, this, [articleUrl]() {
            QDesktopServices::openUrl(QUrl(articleUrl));
        });

        QAction* copyUrlAct = menu.addAction(
            QIcon::fromTheme(QStringLiteral("edit-copy")),
            "Copy URL");
        connect(copyUrlAct, &QAction::triggered, this, [this, articleUrl]() {
            if (QClipboard* cb = QGuiApplication::clipboard()) {
                cb->setText(articleUrl);
                setStatus("Copied URL to clipboard.");
            }
        });
    }

    menu.addSeparator();
    if (m_actSelectAll) menu.addAction(m_actSelectAll);
    if (m_actSelectNone) menu.addAction(m_actSelectNone);

    menu.exec(m_articleView->viewport()->mapToGlobal(pos));
}

void MainWindow::stageSelectedOrHighlighted() {
    if (m_busy) return;
    auto checkedRows = m_articleModels[m_activeSource]->selectedSourceRows();
    auto items = m_articleModels[m_activeSource]->selectedItems();
    if (items.empty() && m_articleView->selectionModel()) {
        const auto rows = m_articleView->selectionModel()->selectedRows(0);
        for (const QModelIndex& proxyIdx : rows) {
            if (auto item = m_articleModels[m_activeSource]->stageItemAt(
                    m_articleProxy->mapToSource(proxyIdx).row())) {
                items.push_back(std::move(*item));
            }
        }
    }
    stageItems(m_activeSource, std::move(items), std::move(checkedRows));
}

void MainWindow::onArticleDoubleClicked(const QModelIndex& proxyIndex) {
    if (m_busy || !proxyIndex.isValid()) return;
    int sourceRow = m_articleProxy->mapToSource(proxyIndex).row();
    if (auto item = m_articleModels[m_activeSource]->stageItemAt(sourceRow)) {
        stageItems(m_activeSource, {*item});
    }
}

void MainWindow::stageItems(int sourceIndex,
                            std::vector<StageItem> items,
                            std::vector<int> checkedRowsToClear) {
    if (m_busy) return;
    if (m_selectedBookId == -1) {
        setStatus("Create or select a Book before staging.", true);
        return;
    }
    if (items.empty()) {
        setStatus("No articles selected.", true);
        return;
    }

    StageOptions opts;
    opts.resolve_stubs = m_config.get_bool("fetching", "enable_stub_resolving", true);
    opts.stub_char_threshold = static_cast<size_t>(std::max(0, m_config.get_int("fetching", "stub_char_threshold", 1000)));
    opts.request_delay_ms = std::max(0, m_config.get_int("fetching", "request_delay_ms", 1000));

    auto cancelFlag = beginOperationCancelToken();
    StubResolver resolver = make_resolver(sourceIndex, &m_minifluxFetcher, &m_htmlExtractor, cancelFlag.get());
    int64_t bookId = m_selectedBookId;
    QString bookTitle = currentBookTitle();

    setBusy(true);
    setStatus(QString("Staging %1 article(s) into \"%2\"…").arg(items.size()).arg(bookTitle));

    m_workers.launch([this, sourceIndex, bookId, bookTitle, items = std::move(items),
                      checkedRowsToClear = std::move(checkedRowsToClear),
                      opts, resolver = std::move(resolver), cancelFlag]() mutable {
        try {
            StageResult res = stage_articles(
                m_db, bookId, items, opts, resolver,
                [this](const std::string& msg) { setStatus(QString::fromStdString(msg)); },
                cancelFlag.get());

            QMetaObject::invokeMethod(this, [this, sourceIndex, res, bookTitle,
                                             checkedRowsToClear = std::move(checkedRowsToClear),
                                             cancelFlag]() mutable {
                if (m_workers.is_shutting_down()) return;
                if (res.staged > 0 && !checkedRowsToClear.empty()) {
                    if (static_cast<size_t>(res.staged) < checkedRowsToClear.size()) {
                        checkedRowsToClear.resize(static_cast<size_t>(res.staged));
                    }
                    if (auto* model = articleModel(sourceIndex)) {
                        model->setRowsSelected(checkedRowsToClear, false);
                    }
                }
                if (cancelFlag->load()) {
                    if (res.staged > 0) refreshBooks();
                    setStatus(res.staged > 0
                                  ? QString("Canceled after staging %1 article(s).").arg(res.staged)
                                  : QStringLiteral("Canceled."),
                              false);
                    setBusy(false);
                    return;
                }
                refreshBooks();
                QString summary = QString("Staged %1 article(s) into \"%2\"").arg(res.staged).arg(bookTitle);
                if (res.stub_failures > 0) {
                    summary += QString(" (%1 stub fallback(s))").arg(res.stub_failures);
                }
                setStatus(summary);
                setBusy(false);
            }, Qt::QueuedConnection);
        } catch (const std::exception& e) {
            setStatus(cancelFlag->load()
                          ? QStringLiteral("Canceled.")
                          : ("Staging error: " + QString::fromStdString(e.what())),
                      !cancelFlag->load());
            setBusy(false);
        } catch (...) {
            setStatus(cancelFlag->load()
                          ? QStringLiteral("Canceled.")
                          : QStringLiteral("Unexpected staging error."),
                      !cancelFlag->load());
            setBusy(false);
        }
    });
}

// ── Books & Chapters ─────────────────────────────────────────────────────────

ArticleTableModel* MainWindow::articleModel(int sourceIndex) const {
    if (sourceIndex < 0 || sourceIndex >= 3) return nullptr;
    return m_articleModels[sourceIndex];
}

int MainWindow::chapterCount() const {
    return static_cast<int>(m_chapters.size());
}

void MainWindow::refreshBooks() {
    m_books = m_db.list_books();
    QSignalBlocker block(m_bookCombo);
    m_bookCombo->clear();

    if (m_books.empty()) {
        m_selectedBookId = -1;
        m_bookCombo->addItem("(No books)", static_cast<qint64>(-1));
        refreshChapters();
        updateOutputPlaceholder();
        updateBookControlsState();
        return;
    }

    int matchedIdx = -1;
    for (int i = 0; i < static_cast<int>(m_books.size()); ++i) {
        const auto& b = m_books[static_cast<size_t>(i)];
        m_bookCombo->addItem(
            QString("%1 (%2 ch)").arg(QString::fromStdString(b.title)).arg(b.chapter_count),
            static_cast<qint64>(b.id));
        if (b.id == m_selectedBookId) matchedIdx = i;
    }

    if (matchedIdx < 0) {
        matchedIdx = 0;
        m_selectedBookId = m_books[0].id;
        persistInt64("general", "selected_book_id", m_selectedBookId);
    }
    m_bookCombo->setCurrentIndex(matchedIdx);
    refreshChapters();
    updateOutputPlaceholder();
    updateBookControlsState();
}

void MainWindow::refreshChapters() {
    m_rebuildingChapters = true;
    int prevRow = m_chapterList->currentRow();
    m_chapters.clear();
    m_chapterList->clear();

    if (m_selectedBookId != -1) {
        m_chapters = m_db.get_chapters(m_selectedBookId);
        for (int i = 0; i < static_cast<int>(m_chapters.size()); ++i) {
            const auto& c = m_chapters[static_cast<size_t>(i)];
            QString label = QString("%1. %2").arg(i + 1).arg(QString::fromStdString(c.subject));
            if (!c.sender.empty()) label += " — " + QString::fromStdString(c.sender);
            auto* item = new QListWidgetItem(label, m_chapterList);
            QString tip = QString::fromStdString(c.subject);
            if (!c.sender.empty()) tip += "\nAuthor: " + QString::fromStdString(c.sender);
            item->setToolTip(tip);
            item->setData(Qt::UserRole, static_cast<qint64>(c.id));
        }
        if (prevRow >= 0 && prevRow < m_chapterList->count()) {
            m_chapterList->setCurrentRow(prevRow);
        }
    }

    m_rebuildingChapters = false;
    m_chapterHeaderLabel->setText(QString("Chapters (%1)").arg(m_chapters.size()));
    updateEmptyPlaceholders();
    updateBookControlsState();
    updateChapterButtonsState();
}

void MainWindow::onBookActivated(int comboIndex) {
    if (m_busy || comboIndex < 0) return;
    int64_t nextId = m_bookCombo->itemData(comboIndex).toLongLong();
    if (nextId == m_selectedBookId) return;

    m_selectedBookId = nextId;
    m_outputPathEdit->clear();
    persistInt64("general", "selected_book_id", m_selectedBookId);
    refreshChapters();
    updateOutputPlaceholder();
}

bool MainWindow::createBookByTitle(const QString& title) {
    QString clean = title.trimmed();
    if (m_busy || clean.isEmpty()) return false;
    int64_t id = m_db.create_book(clean.toStdString());
    m_selectedBookId = id;
    m_outputPathEdit->clear();
    persistInt64("general", "selected_book_id", id);
    refreshBooks();
    setStatus("Created book: " + clean);
    return true;
}

void MainWindow::createBookInteractive() {
    if (m_busy) return;
    bool ok = false;
    QString title = QInputDialog::getText(this, "New Book", "Book title:", QLineEdit::Normal, "", &ok);
    if (ok && !title.trimmed().isEmpty()) {
        createBookByTitle(title);
    }
}

void MainWindow::deleteActiveBookInteractive() {
    if (m_busy || m_selectedBookId == -1) return;
    QString title = currentBookTitle();
    if (!confirmDestructive(
            "Delete Book",
            QString("Delete \"%1\" and all %2 chapter(s)?").arg(title).arg(m_chapters.size()),
            "Delete Book")) {
        return;
    }

    m_db.delete_book(m_selectedBookId);
    m_selectedBookId = -1;
    m_outputPathEdit->clear();
    refreshBooks();
    setStatus("Deleted book: " + title);
}

std::vector<int> MainWindow::selectedChapterRows() const {
    std::vector<int> rows;
    if (m_chapterList && m_chapterList->selectionModel()) {
        const auto idxs = m_chapterList->selectionModel()->selectedRows();
        rows.reserve(static_cast<size_t>(idxs.size()));
        for (const QModelIndex& idx : idxs) {
            int r = idx.row();
            if (r >= 0 && r < static_cast<int>(m_chapters.size())) {
                rows.push_back(r);
            }
        }
    }
    if (rows.empty() && m_chapterList) {
        int cur = m_chapterList->currentRow();
        if (cur >= 0 && cur < static_cast<int>(m_chapters.size())) {
            rows.push_back(cur);
        }
    }
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}

bool MainWindow::moveChapterByDelta(int delta) {
    if (m_busy || m_selectedBookId == -1) return false;
    auto rows = selectedChapterRows();
    if (rows.size() != 1) return false;
    int row = rows[0];
    int target = row + delta;
    if (target < 0 || target >= static_cast<int>(m_chapters.size())) return false;

    int64_t cid = m_chapters[static_cast<size_t>(row)].id;
    if (!m_db.move_chapter(m_selectedBookId, cid, delta)) return false;

    refreshChapters();
    m_chapterList->setCurrentRow(target);
    return true;
}

bool MainWindow::deleteSelectedChapter() {
    if (m_busy || m_selectedBookId == -1) return false;
    auto rows = selectedChapterRows();
    if (rows.empty()) return false;

    int firstRow = rows.front();
    for (int r : rows) {
        m_db.delete_chapter(m_chapters[static_cast<size_t>(r)].id);
    }
    m_db.renumber_chapters(m_selectedBookId);
    refreshBooks();
    if (m_chapterList->count() > 0) {
        m_chapterList->setCurrentRow(std::min(firstRow, m_chapterList->count() - 1));
    }
    return true;
}

void MainWindow::showChapterContextMenu(const QPoint& pos) {
    QListWidgetItem* item = m_chapterList->itemAt(pos);
    if (item && !item->isSelected()) {
        m_chapterList->setCurrentItem(item, QItemSelectionModel::ClearAndSelect);
    }
    updateChapterButtonsState();

    QMenu menu(this);
    if (m_actChUp) menu.addAction(m_actChUp);
    if (m_actChDown) menu.addAction(m_actChDown);
    menu.addSeparator();
    if (m_actChSort) menu.addAction(m_actChSort);
    if (m_actChReverse) menu.addAction(m_actChReverse);
    menu.addSeparator();
    if (m_actChRemove) menu.addAction(m_actChRemove);
    if (m_actChClear) menu.addAction(m_actChClear);

    menu.exec(m_chapterList->viewport()->mapToGlobal(pos));
}

void MainWindow::autoSortChapters() {
    if (m_busy || m_selectedBookId == -1) return;
    m_db.auto_sort_chapters(m_selectedBookId);
    refreshChapters();
    setStatus("Chapters auto-sorted by numeric title.");
}

void MainWindow::reverseChapterOrder() {
    if (m_busy || m_selectedBookId == -1) return;
    m_db.reverse_chapter_order(m_selectedBookId);
    refreshChapters();
    setStatus("Reversed chapter order.");
}

void MainWindow::clearAllChaptersInteractive() {
    if (m_busy || m_selectedBookId == -1 || m_chapters.empty()) return;
    if (!confirmDestructive(
            "Clear All Chapters",
            QString("Remove all staged chapters from \"%1\"?").arg(currentBookTitle()),
            "Clear All Chapters")) {
        return;
    }

    m_db.delete_all_chapters(m_selectedBookId);
    refreshBooks();
    setStatus("Cleared all chapters.");
}

void MainWindow::syncDraggedChapterOrder() {
    if (m_busy || m_selectedBookId == -1) return;
    int count = m_chapterList->count();
    int selected = m_chapterList->currentRow();
    std::vector<int64_t> ids;
    ids.reserve(static_cast<size_t>(std::max(0, count)));
    for (int i = 0; i < count; ++i) {
        QListWidgetItem* item = m_chapterList->item(i);
        if (!item) continue;
        int64_t cid = item->data(Qt::UserRole).toLongLong();
        if (cid > 0) ids.push_back(cid);
    }
    m_db.reorder_chapters(ids);
    refreshChapters();
    if (selected >= 0 && selected < m_chapterList->count()) {
        m_chapterList->setCurrentRow(selected);
    }
}

void MainWindow::updateBookControlsState() {
    bool hasBook = (m_selectedBookId != -1);
    bool canBuild = !m_busy && hasBook && !m_chapters.empty();
    m_bookCombo->setEnabled(!m_busy && !m_books.empty());
    m_newBookBtn->setEnabled(!m_busy);
    m_delBookBtn->setEnabled(!m_busy && hasBook);
    m_buildBtn->setEnabled(canBuild);
    if (m_actNewBook) m_actNewBook->setEnabled(!m_busy);
    if (m_actDelBook) m_actDelBook->setEnabled(!m_busy && hasBook);
    if (m_actBuild) m_actBuild->setEnabled(canBuild);
    updateStageButtonLabel();
}

void MainWindow::updateChapterButtonsState() {
    int count = m_chapterList->count();
    auto rows = selectedChapterRows();
    bool hasAnySelection = !rows.empty();
    bool singleSelection = (rows.size() == 1);
    bool canUp = !m_busy && singleSelection && rows[0] > 0;
    bool canDown = !m_busy && singleSelection && rows[0] + 1 < count;
    bool canMulti = !m_busy && count > 1;
    bool canRemove = !m_busy && hasAnySelection;
    bool canClear = !m_busy && count > 0;
    m_chUpBtn->setEnabled(canUp);
    m_chDownBtn->setEnabled(canDown);
    m_chSortBtn->setEnabled(canMulti);
    m_chReverseBtn->setEnabled(canMulti);
    m_chRemoveBtn->setEnabled(canRemove);
    m_chClearBtn->setEnabled(canClear);
    if (m_actChUp) m_actChUp->setEnabled(canUp);
    if (m_actChDown) m_actChDown->setEnabled(canDown);
    if (m_actChSort) m_actChSort->setEnabled(canMulti);
    if (m_actChReverse) m_actChReverse->setEnabled(canMulti);
    if (m_actChRemove) {
        m_actChRemove->setEnabled(canRemove);
        m_actChRemove->setText(rows.size() > 1
                                   ? QString("Remove %1 Selected &Chapters").arg(rows.size())
                                   : QStringLiteral("Remove Selected &Chapter"));
    }
    if (m_actChClear) m_actChClear->setEnabled(canClear);
}

// ── Build EPUB & Settings ────────────────────────────────────────────────────

void MainWindow::updateOutputPlaceholder() {
    QString title = currentBookTitle();
    if (title.isEmpty()) {
        m_outputPathEdit->setPlaceholderText("Select or create a book");
        return;
    }
    std::string defaultFolder = m_config.get("general", "default_folder", "");
    m_outputPathEdit->setPlaceholderText(QString::fromStdString(
        resolve_epub_output_path(title.toStdString(), "", defaultFolder)));
}

void MainWindow::browseBuildOutputFolder() {
    QString initialDir = m_outputPathEdit->text().trimmed();
    if (!initialDir.isEmpty()) {
        QFileInfo fi(initialDir);
        if (initialDir.endsWith(QStringLiteral(".epub"), Qt::CaseInsensitive) || fi.isFile()) {
            initialDir = fi.absolutePath();
        }
    } else {
        std::string defaultFolder = m_config.get("general", "default_folder", "");
        if (!defaultFolder.empty()) {
            initialDir = QString::fromStdString(defaultFolder);
        } else {
            initialDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        }
    }
    QString chosen = QFileDialog::getExistingDirectory(this, "Select EPUB Output Folder", initialDir);
    if (!chosen.isEmpty()) {
        m_outputPathEdit->setText(chosen);
    }
}

void MainWindow::buildEpubAction() {
    if (m_busy || m_selectedBookId == -1) return;
    auto chapters = m_db.get_chapters(m_selectedBookId);
    if (chapters.empty()) {
        setStatus("No chapters staged in active book.", true);
        return;
    }

    QString qTitle = currentBookTitle();
    std::string bookTitle = qTitle.isEmpty() ? "book" : qTitle.toStdString();

    BuildOptions opts;
    QString author = m_authorEdit->text().trimmed();
    QString publisher = m_publisherEdit->text().trimmed();
    opts.author = author.isEmpty() ? "Unknown" : author.toStdString();
    opts.publisher = publisher.isEmpty() ? "Endpaper" : publisher.toStdString();
    opts.explicit_path = m_outputPathEdit->text().trimmed().toStdString();
    opts.default_folder = m_config.get("general", "default_folder", "");
    opts.append = m_appendCheck->isChecked();
    opts.simplify = m_simplifyCheck->isChecked();
    opts.keep_images = m_keepImagesCheck->isChecked();

    if (m_openOutputBtn) m_openOutputBtn->setVisible(false);
    auto cancelFlag = beginOperationCancelToken();
    setBusy(true);
    setStatus(QString("Building EPUB: %1…").arg(QString::fromStdString(bookTitle)));

    m_workers.launch([this, bookTitle, chapters = std::move(chapters), opts, cancelFlag]() {
        try {
            BuildResult res = build_book_epub(
                bookTitle, chapters, opts,
                [this](const std::string& step) { setStatus(QString::fromStdString(step)); },
                cancelFlag.get());

            QMetaObject::invokeMethod(this, [this, res, keepImages = opts.keep_images, cancelFlag]() {
                if (m_workers.is_shutting_down()) return;
                if (cancelFlag->load()) {
                    setStatus("Canceled.", false);
                    setBusy(false);
                    return;
                }
                m_lastBuiltOutputDir = QFileInfo(QString::fromStdString(res.output_path)).absolutePath();
                if (m_openOutputBtn) {
                    m_openOutputBtn->setVisible(!m_lastBuiltOutputDir.isEmpty());
                }
                setStatus(QString::fromStdString(format_build_summary(res, keepImages)), false);
                setBusy(false);
            }, Qt::QueuedConnection);
        } catch (const std::exception& e) {
            setStatus(cancelFlag->load()
                          ? QStringLiteral("Canceled.")
                          : ("Build error: " + QString::fromStdString(e.what())),
                      !cancelFlag->load());
            setBusy(false);
        } catch (...) {
            setStatus(cancelFlag->load()
                          ? QStringLiteral("Canceled.")
                          : QStringLiteral("Unexpected build error."),
                      !cancelFlag->load());
            setBusy(false);
        }
    });
}

void MainWindow::openSettings() {
    std::string prevAuthor = m_config.get("epub", "author", "Unknown");
    std::string prevPublisher = m_config.get("epub", "publisher", "Endpaper");

    SettingsDialog dlg(m_config, m_db, m_fetcher, m_allFolders, this);
    bool accepted = (dlg.exec() == QDialog::Accepted);

    m_akonadiAvailable = dlg.akonadiAvailable();
    updateAkonadiFooter();

    if (dlg.foldersChanged()) {
        m_folderPrefs = m_db.load_folder_prefs();
        rebuildKMailFolderTree();
    }

    if (!accepted) return;

    m_minifluxFetcher.set_credentials(
        m_config.get("miniflux", "url", ""),
        m_config.get("miniflux", "token", ""));
    m_articleProxy->setFuzzySearch(fuzzySearch());

    if (m_authorEdit->text().trimmed().toStdString() == prevAuthor) {
        m_authorEdit->setText(QString::fromStdString(m_config.get("epub", "author", "Unknown")));
    }
    if (m_publisherEdit->text().trimmed().toStdString() == prevPublisher) {
        m_publisherEdit->setText(QString::fromStdString(m_config.get("epub", "publisher", "Endpaper")));
    }

    updateOutputPlaceholder();
    updateEmptyPlaceholders();
    setStatus("Settings saved.");
}

} // namespace endpaper

#include "locationstab.h"

#include <QPainter>
#include <QtMath>

#include "backend/persistentstate.h"
#include "graphicresources/imageresourcessvg.h"
#include "commongraphics/commongraphics.h"
#include "graphicresources/fontmanager.h"
#include "dpiscalemanager.h"
#include "languagecontroller.h"
#include "tooltips/tooltiptypes.h"
#include "tooltips/tooltipcontroller.h"
#include "utils/extraconfig.h"
#include "utils/ws_assert.h"

extern QWidget *g_mainWindow;

namespace GuiLocations {

LocationsTab::LocationsTab(QWidget *parent, Preferences *preferences, gui_locations::LocationsModelManager *locationsModelManager) : QWidget(parent)
  , preferences_(preferences)
  , locationsModelManager_(locationsModelManager)
  , curTab_(LOCATION_TAB_ALL_LOCATIONS)
  , lastTab_(LOCATION_TAB_ALL_LOCATIONS)
  , countOfVisibleItemSlots_(7)
  , currentLocationListHeight_(0)
  , isRibbonVisible_(false)
  , showAllTabs_(true)
  , isUnlimitedData_(true) // Assume true until told otherwise, so we make sure not to show the banner unless user is confirmed to be non-premium
  , isDisconnected_(true)
  , refreshPingStateInitialized_(false)
  , lastRefreshPingVisible_(false)
  , lastRefreshPingDisconnected_(true)
{
    connect(preferences_, &Preferences::appSkinChanged, this, &LocationsTab::onAppSkinChanged);

    // all locations
    gui_locations::LocationsView *viewAllLocations = new gui_locations::LocationsView(this, locationsModelManager->sortedLocationsProxyModel());
    connect(viewAllLocations, &gui_locations::LocationsView::selected, this, &LocationsTab::onLocationSelected);
    connect(viewAllLocations, &gui_locations::LocationsView::clickedOnPremiumStarCity, this, &LocationsTab::onClickedOnPremiumStarCity);
    EmptyListWidget *emptyListWidgetAllLocations = new EmptyListWidget(this);
    widgetAllLocations_ = new WidgetSwitcher(this, viewAllLocations, emptyListWidgetAllLocations);

    // custom configs
    gui_locations::LocationsView * viewConfiguredLocations = new gui_locations::LocationsView(this, locationsModelManager->customConfigsProxyModel());
    connect(viewConfiguredLocations, &gui_locations::LocationsView::selected, this, &LocationsTab::onLocationSelected);
    connect(viewConfiguredLocations, &gui_locations::LocationsView::clickedOnPremiumStarCity, this, &LocationsTab::onClickedOnPremiumStarCity);
    EmptyListWidget *emptyListWidgetConfigured = new EmptyListWidget(this);
    emptyListWidgetConfigured->setIcon("locations/EMPTY_CONFIGS");
    connect(emptyListWidgetConfigured, &EmptyListWidget::clicked, [this]() {
        emit addCustomConfigClicked();
    });
    widgetConfiguredLocations_ = new WidgetSwitcher(this, viewConfiguredLocations, emptyListWidgetConfigured);
    widgetConfiguredLocations_->hide();

    // static IPs
    gui_locations::LocationsView *viewStaticIpsLocations_ = new gui_locations::LocationsView(this, locationsModelManager->staticIpsProxyModel());
    connect(viewStaticIpsLocations_, &gui_locations::LocationsView::selected, this, &LocationsTab::onLocationSelected);
    connect(viewStaticIpsLocations_, &gui_locations::LocationsView::clickedOnPremiumStarCity, this, &LocationsTab::onClickedOnPremiumStarCity);
    EmptyListWidget *emptyListWidgetStaticIps = new EmptyListWidget(this);
    emptyListWidgetStaticIps->setIcon("locations/EMPTY_STATIC_IPS");
    emptyListWidgetStaticIps->hide();
    connect(emptyListWidgetStaticIps, &EmptyListWidget::clicked, [this]() {
        emit addStaticIpClicked();
    });
    widgetStaticIpsLocations_ = new WidgetSwitcher(this, viewStaticIpsLocations_, emptyListWidgetStaticIps);
    widgetStaticIpsLocations_->hide();
    connect(widgetStaticIpsLocations_, &WidgetSwitcher::widgetsSwicthed, [this]() {
        updateRibbonVisibility();
    });

    // favorites
    gui_locations::LocationsView *viewFavoriteLocations_ = new gui_locations::LocationsView(this, locationsModelManager->favoriteCitiesProxyModel());
    viewFavoriteLocations_->setShowCountryFlagForCity(true);
    connect(viewFavoriteLocations_, &gui_locations::LocationsView::selected, this, &LocationsTab::onLocationSelected);
    connect(viewFavoriteLocations_, &gui_locations::LocationsView::clickedOnPremiumStarCity, this, &LocationsTab::onClickedOnPremiumStarCity);
    EmptyListWidget *emptyListWidgetFavorites = new EmptyListWidget(this);
    emptyListWidgetFavorites->setIcon("locations/EMPTY_FAVOURITES");
    widgetFavoriteLocations_ = new WidgetSwitcher(this, viewFavoriteLocations_, emptyListWidgetFavorites);
    widgetFavoriteLocations_->hide();

    // search locations
    gui_locations::LocationsView *viewSearchLocations = new gui_locations::LocationsView(this, locationsModelManager->filterLocationsProxyModel());
    connect(viewSearchLocations, &gui_locations::LocationsView::selected, this, &LocationsTab::onLocationSelected);
    connect(viewSearchLocations, &gui_locations::LocationsView::clickedOnPremiumStarCity, this, &LocationsTab::onClickedOnPremiumStarCity);
    EmptyListWidget *emptyListWidgetSearchLocations = new EmptyListWidget(this);
    widgetSearchLocations_ = new WidgetSwitcher(this, viewSearchLocations, emptyListWidgetSearchLocations);
    widgetSearchLocations_->hide();

    auto onRePingLocation = [this](const LocationID &lid) {
        emit rePingLocationClicked(lid);
    };
    connect(viewAllLocations, &gui_locations::LocationsView::rePingLocationClicked, onRePingLocation);
    connect(viewConfiguredLocations, &gui_locations::LocationsView::rePingLocationClicked, onRePingLocation);
    connect(viewStaticIpsLocations_, &gui_locations::LocationsView::rePingLocationClicked, onRePingLocation);
    connect(viewFavoriteLocations_, &gui_locations::LocationsView::rePingLocationClicked, onRePingLocation);
    connect(viewSearchLocations, &gui_locations::LocationsView::rePingLocationClicked, onRePingLocation);

    auto onEmptyListChanged = [this](bool) {
        updateRefreshPingButtonState();
        update();
    };
    connect(viewAllLocations, &gui_locations::LocationsView::emptyListStateChanged, this, onEmptyListChanged);
    connect(viewConfiguredLocations, &gui_locations::LocationsView::emptyListStateChanged, this, onEmptyListChanged);
    connect(viewStaticIpsLocations_, &gui_locations::LocationsView::emptyListStateChanged, this, onEmptyListChanged);
    connect(viewFavoriteLocations_, &gui_locations::LocationsView::emptyListStateChanged, this, onEmptyListChanged);
    connect(viewSearchLocations, &gui_locations::LocationsView::emptyListStateChanged, this, onEmptyListChanged);

    btnRefreshPing_ = new CommonWidgets::IconButtonWidget("REFRESH_ICON", this);
    connect(btnRefreshPing_, &CommonWidgets::IconButtonWidget::hoverEnter, this, &LocationsTab::onRefreshPingHoverEnter);
    connect(btnRefreshPing_, &CommonWidgets::IconButtonWidget::hoverLeave, this, &LocationsTab::onRefreshPingHoverLeave);
    connect(btnRefreshPing_, &QPushButton::clicked, this, &LocationsTab::onRefreshPingClicked);

    staticIPDeviceInfo_ = new StaticIPDeviceInfo(this);
    connect(staticIPDeviceInfo_, &StaticIPDeviceInfo::addStaticIpClicked, this, &LocationsTab::addStaticIpClicked);
    staticIPDeviceInfo_->hide();

    configFooterInfo_ = new ConfigFooterInfo(this);
    configFooterInfo_->hide();

    connect(configFooterInfo_, &ConfigFooterInfo::clearCustomConfigClicked, this, &LocationsTab::clearCustomConfigClicked);
    connect(configFooterInfo_, &ConfigFooterInfo::addCustomConfigClicked, this, &LocationsTab::addCustomConfigClicked);

    upgradeBanner_ = new UpgradeBanner(this);
    upgradeBanner_->hide();
    connect(upgradeBanner_, &UpgradeBanner::clicked, this, &LocationsTab::upgradeBannerClicked);

    updateLocationWidgetsGeometry(LOCATION_ITEM_HEIGHT * countOfVisibleItemSlots_);

    connect(locationsModelManager, &gui_locations::LocationsModelManager::deviceNameChanged, this, &LocationsTab::onDeviceNameChanged);
    updateCustomConfigsEmptyListVisibility();

    connect(&LanguageController::instance(), &LanguageController::languageChanged, this, &LocationsTab::onLanguageChanged);
    onLanguageChanged();

    onClickAllLocations();
}

int LocationsTab::getCountVisibleItems()
{
    return countOfVisibleItemSlots_;
}

void LocationsTab::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);

    QPainter painter(this);

    QRect bkgd(0, 0, geometry().width(), geometry().height());
    painter.fillRect(bkgd, FontManager::instance().getMidnightColor());

    WidgetSwitcher *currentWidget = getCurrentWidget();
    int count = currentWidget ? currentWidget->locationsView()->count() : 0;

    QFont font = FontManager::instance().getFont(12, QFont::DemiBold);
    font.setLetterSpacing(QFont::AbsoluteSpacing, 0.96 * G_SCALE);
    painter.setFont(font);

    QString text;
    if (count == 0) {
        text = "";
    } else if (curTab_ == LOCATION_TAB_ALL_LOCATIONS) {
        text = tr("ALL LOCATIONS");
    } else if (curTab_ == LOCATION_TAB_FAVORITE_LOCATIONS) {
        text = tr("FAVOURITES");
    } else if (curTab_ == LOCATION_TAB_STATIC_IPS_LOCATIONS) {
        text = tr("STATIC IPs");
    } else if (curTab_ == LOCATION_TAB_CONFIGURED_LOCATIONS) {
        text = tr("CUSTOM CONFIGs");
    } else if (curTab_ == LOCATION_TAB_SEARCH_LOCATIONS) {
        text = tr("SEARCH");
    }

    if (!text.isEmpty()) {
        int baseY = preferences_->appSkin() == APP_SKIN::APP_SKIN_VAN_GOGH ? 18*G_SCALE : 38*G_SCALE;
        int baseX = 16*G_SCALE;

        painter.setPen(Qt::white);
        painter.setOpacity(OPACITY_SEVENTY);
        painter.drawText(QRect(baseX, baseY, geometry().width() - 32*G_SCALE, headerHeight()*G_SCALE), Qt::AlignLeft, text);

        QFontMetrics fm(font);
        int textWidth = fm.horizontalAdvance(text);

        int separatorX = baseX + textWidth + 8*G_SCALE;
        int textHeight = fm.height();
        int separatorY = baseY + (textHeight - 16*G_SCALE) / 2;

        painter.setOpacity(0.2);
        painter.fillRect(QRect(separatorX, separatorY, 1*G_SCALE, 16*G_SCALE), QColor(217, 217, 217));

        int countX = separatorX + 1*G_SCALE + 8*G_SCALE;
        painter.setOpacity(OPACITY_SEVENTY);
        painter.setPen(Qt::white);
        QFont countFont = FontManager::instance().getFont(12, QFont::Normal);
        painter.setFont(countFont);
        painter.drawText(QRect(countX, baseY, geometry().width() - countX, headerHeight()*G_SCALE), Qt::AlignLeft, QString::number(count));
    }
}

void LocationsTab::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateRefreshPingButtonGeometry();
}

void LocationsTab::onClickAllLocations()
{
    curTab_ = LOCATION_TAB_ALL_LOCATIONS;
    ///widgetAllLocations_->startAnimationWithPixmap(this->grab(QRect(0, TAB_HEADER_HEIGHT* G_SCALE, width(), height() - TAB_HEADER_HEIGHT* G_SCALE)));
    widgetConfiguredLocations_->hide();
    widgetStaticIpsLocations_->hide();
    widgetFavoriteLocations_->hide();
    widgetSearchLocations_->hide();
    widgetAllLocations_->show();
    widgetAllLocations_->raise();
    updateRibbonVisibility();
    updateRefreshPingButtonState();
    update();
}

void LocationsTab::onClickConfiguredLocations()
{
    curTab_ = LOCATION_TAB_CONFIGURED_LOCATIONS;
    ///widgetConfiguredLocations_->startAnimationWithPixmap(this->grab(QRect(0, TAB_HEADER_HEIGHT* G_SCALE, width(), height() - TAB_HEADER_HEIGHT* G_SCALE)));
    widgetAllLocations_->hide();
    widgetStaticIpsLocations_->hide();
    widgetFavoriteLocations_->hide();
    widgetSearchLocations_->hide();
    widgetConfiguredLocations_->show();
    widgetConfiguredLocations_->raise();
    updateRibbonVisibility();
    updateRefreshPingButtonState();
    update();
}

void LocationsTab::onClickStaticIpsLocations()
{
    curTab_ = LOCATION_TAB_STATIC_IPS_LOCATIONS;
    ///widgetStaticIpsLocations_->startAnimationWithPixmap(this->grab(QRect(0, TAB_HEADER_HEIGHT* G_SCALE, width(), height() - TAB_HEADER_HEIGHT* G_SCALE)));
    widgetAllLocations_->hide();
    widgetConfiguredLocations_->hide();
    widgetFavoriteLocations_->hide();
    widgetSearchLocations_->hide();
    widgetStaticIpsLocations_->show();
    widgetStaticIpsLocations_->raise();
    updateRibbonVisibility();
    updateRefreshPingButtonState();
    update();
}

void LocationsTab::onClickFavoriteLocations()
{
    curTab_ = LOCATION_TAB_FAVORITE_LOCATIONS;
    ///widgetFavoriteLocations_->startAnimationWithPixmap(this->grab(QRect(0, TAB_HEADER_HEIGHT* G_SCALE, width(), height() - TAB_HEADER_HEIGHT* G_SCALE)));
    widgetAllLocations_->hide();
    widgetConfiguredLocations_->hide();
    widgetStaticIpsLocations_->hide();
    widgetSearchLocations_->hide();
    widgetFavoriteLocations_->show();
    widgetFavoriteLocations_->raise();
    updateRibbonVisibility();
    updateRefreshPingButtonState();
    update();
}

void LocationsTab::onClickSearchLocations()
{
    // Don't switch to search tab yet
    // Tab will be switched when user actually types something (see onSearchFilterChanged)
}

void LocationsTab::onDeviceNameChanged(const QString &deviceName)
{
    staticIPDeviceInfo_->setDeviceName(deviceName);
}

void LocationsTab::onAddCustomConfigClicked()
{
    emit addCustomConfigClicked();
}

void LocationsTab::onLocationSelected(const LocationID &lid)
{
    emit selected(lid);
}

void LocationsTab::onClickedOnPremiumStarCity()
{
    emit clickedOnPremiumStarCity();
}

WidgetSwitcher *LocationsTab::getCurrentWidget() const
{
    switch (curTab_) {
        case LOCATION_TAB_ALL_LOCATIONS:
            return widgetAllLocations_;
        case LOCATION_TAB_FAVORITE_LOCATIONS:
            return widgetFavoriteLocations_;
        case LOCATION_TAB_STATIC_IPS_LOCATIONS:
            return widgetStaticIpsLocations_;
        case LOCATION_TAB_CONFIGURED_LOCATIONS:
            return widgetConfiguredLocations_;
        case LOCATION_TAB_SEARCH_LOCATIONS:
            return widgetSearchLocations_;
        default:
            WS_ASSERT(false);
            return nullptr;
    }
}

void LocationsTab::updateCurrentWidgetGeometry(int newHeight)
{
    updateLocationWidgetsGeometry(newHeight, true);
}

void LocationsTab::updateLocationWidgetsGeometry(int newHeight, bool currentOnly)
{
    currentLocationListHeight_ = newHeight;

    int topAreaHeight = headerHeight() * G_SCALE;
    int scaledHeight = qCeil(newHeight * G_SCALE);
    int scaledWidth = WINDOW_WIDTH * G_SCALE;

    int allRibbonHeight = !isUnlimitedData_ ? 72 * G_SCALE : 0;
    int staticIpRibbonHeight = !widgetStaticIpsLocations_->locationsView()->isEmptyList() ? RIBBON_HEIGHT * G_SCALE : 0;
    int customConfigRibbonHeight = !configFooterInfo_->text().isEmpty() ? RIBBON_HEIGHT * G_SCALE : 0;

    int upgradeBannerY = topAreaHeight + scaledHeight - 72 * G_SCALE + 4 * G_SCALE;
    int footerRibbonY = topAreaHeight + scaledHeight - RIBBON_HEIGHT * G_SCALE;

    if (currentOnly) {
        if (curTab_ == LOCATION_TAB_ALL_LOCATIONS) {
            widgetAllLocations_->setGeometry(0, topAreaHeight, scaledWidth, scaledHeight - allRibbonHeight);
            upgradeBanner_->setGeometry(8*G_SCALE, upgradeBannerY, scaledWidth - 16*G_SCALE, 64*G_SCALE);
        } else if (curTab_ == LOCATION_TAB_STATIC_IPS_LOCATIONS) {
            widgetStaticIpsLocations_->setGeometry(0, topAreaHeight, scaledWidth, scaledHeight - staticIpRibbonHeight);
            staticIPDeviceInfo_->setGeometry(0, footerRibbonY, scaledWidth, RIBBON_HEIGHT * G_SCALE);
        } else if (curTab_ == LOCATION_TAB_CONFIGURED_LOCATIONS) {
            widgetConfiguredLocations_->setGeometry(0, topAreaHeight, scaledWidth, scaledHeight - customConfigRibbonHeight);
            configFooterInfo_->setGeometry(0, footerRibbonY, scaledWidth, RIBBON_HEIGHT * G_SCALE);
        } else if (curTab_ == LOCATION_TAB_FAVORITE_LOCATIONS) {
            widgetFavoriteLocations_->setGeometry(0, topAreaHeight, scaledWidth, scaledHeight);
        } else if (curTab_ == LOCATION_TAB_SEARCH_LOCATIONS) {
            widgetSearchLocations_->setGeometry(0, topAreaHeight, scaledWidth, scaledHeight);
        }
    } else {
        widgetAllLocations_->setGeometry(0, topAreaHeight, scaledWidth, scaledHeight - allRibbonHeight);
        widgetFavoriteLocations_->setGeometry(0, topAreaHeight, scaledWidth, scaledHeight);
        widgetStaticIpsLocations_->setGeometry(0, topAreaHeight, scaledWidth, scaledHeight - staticIpRibbonHeight);
        widgetConfiguredLocations_->setGeometry(0, topAreaHeight, scaledWidth, scaledHeight - customConfigRibbonHeight);
        widgetSearchLocations_->setGeometry(0, topAreaHeight, scaledWidth, scaledHeight);

        staticIPDeviceInfo_->setGeometry(0, footerRibbonY, scaledWidth, RIBBON_HEIGHT * G_SCALE);
        configFooterInfo_->setGeometry(0, footerRibbonY, scaledWidth, RIBBON_HEIGHT * G_SCALE);
        upgradeBanner_->setGeometry(8*G_SCALE, upgradeBannerY, scaledWidth - 16*G_SCALE, 64*G_SCALE);
    }
}

void LocationsTab::updateScaling()
{
    widgetAllLocations_->updateScaling();
    widgetFavoriteLocations_->updateScaling();
    widgetStaticIpsLocations_->updateScaling();
    widgetConfiguredLocations_->updateScaling();
    widgetSearchLocations_->updateScaling();
    staticIPDeviceInfo_->updateScaling();
    configFooterInfo_->updateScaling();
    updateRefreshPingButtonGeometry();
    updateRefreshPingButtonState();
    update();
}

int LocationsTab::unscaledHeightOfItemViewport()
{
    return currentLocationListHeight_;
}

void LocationsTab::setShowLocationLoad(bool showLocationLoad)
{
    widgetAllLocations_->locationsView()->setShowLocationLoad(showLocationLoad);
    widgetConfiguredLocations_->locationsView()->setShowLocationLoad(showLocationLoad);
    widgetStaticIpsLocations_->locationsView()->setShowLocationLoad(showLocationLoad);
    widgetFavoriteLocations_->locationsView()->setShowLocationLoad(showLocationLoad);
    widgetSearchLocations_->locationsView()->setShowLocationLoad(showLocationLoad);
}

void LocationsTab::setCustomConfigsPath(QString path)
{
    configFooterInfo_->setText(path);
    updateCustomConfigsEmptyListVisibility();
    updateRibbonVisibility();
}

void LocationsTab::updateCustomConfigsEmptyListVisibility()
{
    WS_ASSERT(configFooterInfo_ != nullptr);
    if (configFooterInfo_->text().isEmpty()) {
        widgetConfiguredLocations_->emptyListWidget()->setText(
            tr("Choose the directory that contains custom configs you wish to display here"), 200);
        widgetConfiguredLocations_->emptyListWidget()->setButton(tr("Choose"));
    } else {
        widgetConfiguredLocations_->emptyListWidget()->setText(
            tr("The selected directory contains no custom configs"), 200);
        widgetConfiguredLocations_->emptyListWidget()->setButton(QString());
    }
}

void LocationsTab::updateRibbonVisibility()
{
    isRibbonVisible_ = false;

    if (curTab_ == LOCATION_TAB_ALL_LOCATIONS) {
        configFooterInfo_->hide();
        staticIPDeviceInfo_->hide();

        if (!isUnlimitedData_) {
            upgradeBanner_->show();
            upgradeBanner_->raise();
            isRibbonVisible_ = true;
        } else {
            upgradeBanner_->hide();
        }
    } else if (curTab_ == LOCATION_TAB_STATIC_IPS_LOCATIONS) {
        configFooterInfo_->hide();
        upgradeBanner_->hide();

        if (widgetStaticIpsLocations_->locationsView()->isEmptyList()) {
            staticIPDeviceInfo_->hide();
        } else {
            staticIPDeviceInfo_->show();
            staticIPDeviceInfo_->raise();
            isRibbonVisible_ = true;
        }
    } else if (curTab_ == LOCATION_TAB_CONFIGURED_LOCATIONS) {
        staticIPDeviceInfo_->hide();
        upgradeBanner_->hide();

        const bool is_custom_configs_dir_set = !configFooterInfo_->text().isEmpty();
        if (!is_custom_configs_dir_set) {
            configFooterInfo_->hide();
        } else {
            configFooterInfo_->show();
            configFooterInfo_->raise();
            isRibbonVisible_ = true;
        }
    } else {
        configFooterInfo_->hide();
        staticIPDeviceInfo_->hide();
        upgradeBanner_->hide();
    }

    if (currentLocationListHeight_ != 0) {
        updateLocationWidgetsGeometry(currentLocationListHeight_);
    }
}

void LocationsTab::onAppSkinChanged(APP_SKIN s)
{
    Q_UNUSED(s);
    updateRibbonVisibility();
    updateRefreshPingButtonGeometry();
}

void LocationsTab::onLanguageChanged()
{
    widgetSearchLocations_->emptyListWidget()->setText(tr("No locations found"), 200);
    widgetFavoriteLocations_->emptyListWidget()->setText(tr("Nothing to see here..."), 200);
    widgetStaticIpsLocations_->emptyListWidget()->setText(tr("You don't have any Static IPs"), 200);
    widgetAllLocations_->emptyListWidget()->setText(tr("No locations"), 200);
    // Delete old button first
    widgetStaticIpsLocations_->emptyListWidget()->setButton("");
    widgetConfiguredLocations_->emptyListWidget()->setButton("");
    // Set new buttons
    widgetStaticIpsLocations_->emptyListWidget()->setButton(tr("Add"));
    updateCustomConfigsEmptyListVisibility();
    if (btnRefreshPing_ && btnRefreshPing_->underMouse()) {
        onRefreshPingHoverEnter();
    }
}

int LocationsTab::headerHeight() const
{
    if (preferences_->appSkin() == APP_SKIN::APP_SKIN_VAN_GOGH) {
        return 40;
    } else {
        return 60;
    }
}

void LocationsTab::onSearchFilterChanged(const QString &filter)
{
    locationsModelManager_->setFilterString(filter);
    if (filter.isEmpty()) {
        widgetSearchLocations_->locationsView()->collapseAll();
        if (curTab_ == LOCATION_TAB_SEARCH_LOCATIONS) {
            switch (lastTab_) {
                case LOCATION_TAB_ALL_LOCATIONS:
                    onClickAllLocations();
                    break;
                case LOCATION_TAB_CONFIGURED_LOCATIONS:
                    onClickConfiguredLocations();
                    break;
                case LOCATION_TAB_STATIC_IPS_LOCATIONS:
                    onClickStaticIpsLocations();
                    break;
                case LOCATION_TAB_FAVORITE_LOCATIONS:
                    onClickFavoriteLocations();
                    break;
                default:
                    onClickAllLocations();
                    break;
            }
        }
    } else {
        // Switch to search tab when user starts typing
        if (curTab_ != LOCATION_TAB_SEARCH_LOCATIONS) {
            lastTab_ = curTab_;
            curTab_ = LOCATION_TAB_SEARCH_LOCATIONS;
            widgetConfiguredLocations_->hide();
            widgetStaticIpsLocations_->hide();
            widgetFavoriteLocations_->hide();
            widgetAllLocations_->hide();
            widgetSearchLocations_->show();
            widgetSearchLocations_->raise();
            updateRibbonVisibility();
        }
        widgetSearchLocations_->locationsView()->expandAll();
    }
    widgetSearchLocations_->locationsView()->scrollToTop();
    updateRefreshPingButtonState();
    update();
}

void LocationsTab::onLocationsKeyPressed(QKeyEvent *event)
{
    WidgetSwitcher *curWidget = getCurrentWidget();
    if (curWidget && !curWidget->locationsView()->isEmptyList()) {
        curWidget->locationsView()->handleKeyPressEvent(event);
    }
}

void LocationsTab::setDataRemaining(qint64 bytesUsed, qint64 bytesMax)
{
    isUnlimitedData_ = (bytesMax == -1);
    updateRibbonVisibility();
    upgradeBanner_->setDataRemaining(bytesUsed, bytesMax);
}

void LocationsTab::setConnectState(CONNECT_STATE state)
{
    bool isDisconnected = (state == CONNECT_STATE_DISCONNECTED);
    if (isDisconnected_ != isDisconnected) {
        isDisconnected_ = isDisconnected;
        widgetAllLocations_->locationsView()->setIsDisconnected(isDisconnected_);
        widgetConfiguredLocations_->locationsView()->setIsDisconnected(isDisconnected_);
        widgetStaticIpsLocations_->locationsView()->setIsDisconnected(isDisconnected_);
        widgetFavoriteLocations_->locationsView()->setIsDisconnected(isDisconnected_);
        widgetSearchLocations_->locationsView()->setIsDisconnected(isDisconnected_);
        updateRefreshPingButtonState();
        update();
    }
}

void LocationsTab::updateRefreshPingButtonGeometry()
{
    if (btnRefreshPing_) {
        btnRefreshPing_->updateSize();
        int baseY = preferences_->appSkin() == APP_SKIN::APP_SKIN_VAN_GOGH ? 14*G_SCALE : 34*G_SCALE;
        int areaSize = 24 * G_SCALE;
        int areaX = width() - areaSize - 16 * G_SCALE;
        int iconW = btnRefreshPing_->width();
        int iconH = btnRefreshPing_->height();
        int btnX = areaX + (areaSize - iconW) / 2;
        int btnY = baseY + (areaSize - iconH) / 2;
        btnRefreshPing_->setGeometry(btnX, btnY, iconW, iconH);
    }
}

void LocationsTab::updateRefreshPingButtonState()
{
    WidgetSwitcher *currentWidget = getCurrentWidget();
    int count = currentWidget ? currentWidget->locationsView()->count() : 0;
    if (ExtraConfig::instance().getNoPings() || count == 0) {
        if (!refreshPingStateInitialized_ || lastRefreshPingVisible_) {
            btnRefreshPing_->hide();
            TooltipController::instance().hideTooltip(TOOLTIP_ID_LOCATIONS_PING_TIME);
        }
        refreshPingStateInitialized_ = true;
        lastRefreshPingVisible_ = false;
        return;
    }

    bool stateChanged = !refreshPingStateInitialized_ || !lastRefreshPingVisible_ || (lastRefreshPingDisconnected_ != isDisconnected_);
    if (!lastRefreshPingVisible_) {
        btnRefreshPing_->show();
    }

    if (stateChanged) {
        if (isDisconnected_) {
            btnRefreshPing_->setUnhoverHoverOpacity(OPACITY_UNHOVER_ICON_STANDALONE, OPACITY_FULL);
            btnRefreshPing_->animateOpacityChange(btnRefreshPing_->underMouse() ? OPACITY_FULL : OPACITY_UNHOVER_ICON_STANDALONE);
            btnRefreshPing_->setCursor(Qt::PointingHandCursor);
        } else {
            btnRefreshPing_->setUnhoverHoverOpacity(0.25, 0.4);
            btnRefreshPing_->animateOpacityChange(btnRefreshPing_->underMouse() ? 0.4 : 0.25);
            btnRefreshPing_->setCursor(Qt::ForbiddenCursor);
        }
    }

    refreshPingStateInitialized_ = true;
    lastRefreshPingVisible_ = true;
    lastRefreshPingDisconnected_ = isDisconnected_;
}

void LocationsTab::onRefreshPingHoverEnter()
{
    if (!isDisconnected_) {
        btnRefreshPing_->setCursor(Qt::ForbiddenCursor);
    } else {
        btnRefreshPing_->setCursor(Qt::PointingHandCursor);
    }

    QPoint pt = btnRefreshPing_->mapToGlobal(QPoint(btnRefreshPing_->width() / 2, -3 * G_SCALE));
    TooltipInfo ti(TOOLTIP_TYPE_BASIC, TOOLTIP_ID_LOCATIONS_PING_TIME);
    ti.x = pt.x();
    ti.y = pt.y();
    ti.tailtype = TOOLTIP_TAIL_BOTTOM;
    ti.tailPosPercent = 0.5;
    ti.parent = this;
    if (isDisconnected_) {
        ti.title = tr("Refresh Latency (Ping all locations)");
    } else {
        ti.title = tr("Ping unavailable while connected");
    }
    TooltipController::instance().showTooltipBasic(ti);
}

void LocationsTab::onRefreshPingHoverLeave()
{
    TooltipController::instance().hideTooltip(TOOLTIP_ID_LOCATIONS_PING_TIME);
}

void LocationsTab::onRefreshPingClicked()
{
    if (isDisconnected_) {
        if (refreshPingCooldownTimer_.isValid() && refreshPingCooldownTimer_.elapsed() < REFRESH_PING_COOLDOWN_MS) {
            return;
        }
        refreshPingCooldownTimer_.start();
        emit rePingLocationsClicked();
    } else {
        onRefreshPingHoverEnter();
    }
}

} // namespace GuiLocations

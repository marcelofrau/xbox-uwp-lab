#pragma once

namespace XboxProbeBackground
{
    [Windows::Foundation::Metadata::WebHostHidden]
    public ref class MemoryTask sealed : public Windows::ApplicationModel::Background::IBackgroundTask
    {
    public:
        virtual void Run(Windows::ApplicationModel::Background::IBackgroundTaskInstance^ taskInstance);
    };
}

#pragma once

#include "core/OfficeArchive.h"

#include <QTemporaryDir>
#include <memory>

namespace tandem {

// Worker only. Keep the private conversion alive until the Office reader
// has finished. Modern formats use the original path directly.
struct OfficeInput {
    OfficeInput(const QString& source, OfficeArchive::Purpose purpose, const std::atomic<bool>* cancel);

    QString path;
    QString error;
    QString installCommand;

private:
    std::unique_ptr<QTemporaryDir> temporary;
};

}  // namespace tandem

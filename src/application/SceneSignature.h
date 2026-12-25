#pragma once

#include <QByteArray>
#include <QImage>
#include <QVector>

namespace aquatrack::application {

// What a fixed camera is looking at, for telling whether two videos show the
// same place: its outlines (not its brightness), averaged over some frames so
// that passing fish fade. Empty when there is nothing to go by.
[[nodiscard]] QByteArray sceneSignature(const QVector<QImage>& frames);

// Clips from one camera position score 0.6 and up, different places below
// 0.5 (measured on 54 seabed clips of about 20 places). A camera that moved
// is another scene to this.
[[nodiscard]] bool sameScene(const QByteArray& a, const QByteArray& b);

}  // namespace aquatrack::application
